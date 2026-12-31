// rest_api/controllers/BackupController.cc — database backup (admin only).
//
// SRV-003: requires an authenticated admin user and writes the dump to the
// server's backup directory instead of streaming it to the caller.
// SRV-004: the DB password is never placed on the process command line
// (visible in `ps`); pg_dump reads it from a 0600 PGPASSFILE that is deleted
// after the dump completes.
// SRV-005: the connection comes from the configured DbSettings, not the
// non-existent ACADIA_DB_URL environment variable.
// SRV-006: pg_dump runs on a worker thread — the Drogon IO loop is never
// blocked even for multi-GB dumps.

#include "rest_api/controllers/BackupController.h"

#include <drogon/HttpResponse.h>
#include <json/json.h>
#include <spdlog/spdlog.h>

#include <sys/param.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <cstdlib>
#include <ctime>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <unistd.h>
#include <fcntl.h>
#include <vector>
#include <chrono>

namespace acadia::rest
{

namespace
{

// Single-quote a shell argument so it survives metacharacters.
std::string shell_quote(const std::string& s)
{
    std::string out = "'";
    for (char c : s) {
        if (c == '\'')
            out += "'\\''";
        else
            out += c;
    }
    out += "'";
    return out;
}

// libpq DSN value escaping (SRV-083): quote when it contains '=', ' ', or a
// leading/trailing backslash; escape backslash and double-quote inside.
std::string dsn_quote(const std::string& v)
{
    if (!v.empty()) {
        bool need = false;
        for (char c : v) {
            if (c == ' ' || c == '=' || c == '\\' || c == '"' || c == '\t') {
                need = true;
                break;
            }
        }
        if (need) {
            std::string out = "\"";
            for (char c : v) {
                if (c == '\\' || c == '"')
                    out += '\\';
                out += c;
            }
            out += "\"";
            return out;
        }
    }
    return v;
}

// Build a libpq keyword/equals DSN from DbSettings WITHOUT the password
// (the password is passed via PGPASSFILE — SRV-004).
std::string dsn_without_password(const DbSettings& db)
{
    std::ostringstream o;
    o << "host=" << dsn_quote(db.host) << " port=" << db.port << " dbname=" << dsn_quote(db.name) << " user=" << dsn_quote(db.user);
    if (!db.sslmode.empty())
        o << " sslmode=" << dsn_quote(db.sslmode);
    o << " connect_timeout=" << db.connect_timeout;
    return o.str();
}

} // namespace

void BackupController::backup(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // SRV-003 (a): admin role required.
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    if (user_id.empty() || !auth_svc_.is_admin(user_id)) {
        Json::Value err;
        err["error"] = "Forbidden: admin role required";
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k403Forbidden);
        cb(resp);
        return;
    }

    // SRV-006: run the (potentially slow) pg_dump on a worker thread so the
    // Drogon IO thread is never blocked; Drogon invokes the callback safely
    // from any thread.
    // SEC-021: track the worker so it is joined on destruction (no detached
    // thread capturing a dangling this).
    {
        std::lock_guard<std::mutex> lk(workers_mu_);
        workers_.emplace_back([this, cb = std::move(cb)]() mutable { this->run_backup(std::move(cb)); });
    }
}

void BackupController::run_backup(std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    auto finish_error = [cb](drogon::HttpStatusCode code, std::string message, std::string detail = "") {
        Json::Value err;
        err["error"] = message;
        if (!detail.empty())
            err["detail"] = detail;
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(code);
        cb(resp);
    };

    try {
        std::filesystem::path dir{backup_dir_};
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);

        // Timestamped, server-side controlled file name (no caller input).
        std::time_t now = std::time(nullptr);
        char ts_buf[32];
        std::strftime(ts_buf, sizeof(ts_buf), "%Y%m%dT%H%M%SZ", std::gmtime(&now));
        std::string out_path = (dir / ("acadia-backup-" + std::string(ts_buf) + ".dump")).string();

        std::string dsn = dsn_without_password(db_cfg_);

        // SRV-004 + SEC-020: keep the password out of argv / `ps`. libpq
        // reads $PGPASSFILE (format: host:port:dbname:user:password).
        // Create the file with O_CREAT|O_EXCL mode 0600 before writing, use a
        // unique name, and always clean it up (RAII-style guard).
        std::string passfile;
        struct PassfileGuard
        {
            std::string path;
            ~PassfileGuard() { if (!path.empty()) ::unlink(path.c_str()); }
        } pass_guard;
        if (!db_cfg_.password.empty()) {
            passfile = (dir / (".pgpass-" + std::to_string(::getpid()) + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))).string();
            int fd = ::open(passfile.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
            if (fd < 0) {
                return finish_error(drogon::k500InternalServerError, "backup failed", "could not create temporary credential file");
            }
            const std::string content = db_cfg_.host + ":" + std::to_string(db_cfg_.port) + ":" + db_cfg_.name + ":" + db_cfg_.user + ":" + db_cfg_.password + "\n";
            ssize_t wr = ::write(fd, content.data(), content.size());
            ::close(fd);
            if (wr != static_cast<ssize_t>(content.size())) {
                ::unlink(passfile.c_str());
                return finish_error(drogon::k500InternalServerError, "backup failed", "could not write temporary credential file");
            }
            pass_guard.path = passfile;
        }

        // SEC-021: run pg_dump without a shell via fork/execve so no shell
        // metacharacter can be interpreted. PGPASSFILE is passed in the child
        // environment; argv carries only non-secret arguments.
        int exit_code = -1;
        {
            pid_t pid = ::fork();
            if (pid == 0) {
                // Child: set PGPASSFILE and exec pg_dump.
                if (!passfile.empty())
                    ::setenv("PGPASSFILE", passfile.c_str(), 1);
                std::vector<std::string> args = {"pg_dump", "--format=custom", "--no-password", dsn, "-f", out_path};
                std::vector<char*> argv;
                for (auto& a : args) argv.push_back(a.data());
                argv.push_back(nullptr);
                ::execvp("pg_dump", argv.data());
                ::_exit(127);
            } else if (pid < 0) {
                return finish_error(drogon::k500InternalServerError, "backup failed", "fork failed");
            } else {
                int status = 0;
                ::waitpid(pid, &status, 0);
                exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            }
        }
        (void)0;

        if (exit_code != 0) {
            spdlog::error("backup: pg_dump exited with {} (dir={})", exit_code, backup_dir_);
            return finish_error(drogon::k500InternalServerError, "pg_dump exited with error", "exit_code=" + std::to_string(exit_code));
        }

        auto size = std::filesystem::file_size(out_path, ec);
        // BUG-069: prune old backups (keep the most recent 10) to bound disk use.
        try {
            std::vector<std::filesystem::directory_entry> backups;
            for (const auto& de : std::filesystem::directory_iterator(dir)) {
                if (de.is_regular_file() && de.path().filename().string().rfind("acadia-backup-", 0) == 0)
                    backups.push_back(de);
            }
            std::sort(backups.begin(), backups.end(), [](const auto& a, const auto& b) {
                return a.path().filename().string() > b.path().filename().string();
            });
            static constexpr std::size_t kKeep = 10;
            for (std::size_t i = kKeep; i < backups.size(); ++i) {
                std::error_code prune_ec;
                std::filesystem::remove(backups[i].path(), prune_ec);
            }
        } catch (const std::exception&) {
        }
        Json::Value body;
        body["status"] = "ok";
        // BUG-069: do not disclose the server filesystem path.
        body["filename"] = std::filesystem::path(out_path).filename().string();
        body["bytes"] = static_cast<Json::Value::Int64>(ec ? 0 : size);
        auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
        resp->setStatusCode(drogon::k200OK);
        cb(resp);
    }
    catch (const std::exception& e) {
        spdlog::error("backup: unexpected error: {}", e.what());
        finish_error(drogon::k500InternalServerError, "backup failed");
    }
}

} // namespace acadia::rest
