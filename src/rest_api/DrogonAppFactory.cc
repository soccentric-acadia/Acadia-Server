#include "rest_api/DrogonAppFactory.h"
#include "rest_api/controllers/AlertsController.h"
#include "rest_api/controllers/BoardsController.h"
#include "rest_api/controllers/AuditController.h"
#include "rest_api/controllers/ThresholdsController.h"
#include "rest_api/controllers/AuthController.h"
#include "rest_api/controllers/BackupController.h"
#include "rest_api/controllers/ConfigsController.h"
#include "rest_api/controllers/HealthController.h"
#include "rest_api/controllers/LogsController.h"
#include "rest_api/controllers/ModulesController.h"
#include "rest_api/controllers/NotificationsController.h"
#include "rest_api/controllers/OtaController.h"
#include "rest_api/controllers/RunsController.h"
#include "rest_api/controllers/SchedulesController.h"
#include "rest_api/controllers/SettingsController.h"
#include "rest_api/controllers/TargetsController.h"
#include "rest_api/controllers/TemplatesController.h"
#include "rest_api/controllers/UsersController.h"
#include "rest_api/filters/AuthFilter.h"
#include "services/CompareService.h"
#include "rest_api/HttpErrors.h"
#include "util/Errors.h"

#include <cstdlib>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <unordered_map>
#include <spdlog/spdlog.h>

namespace acadia::rest
{

namespace
{
bool env_bool(const char* var, bool def)
{
    const char* v = std::getenv(var);
    if (!v || *v == '\0')
        return def;
    return std::string{v} == "true" || std::string{v} == "1" || std::string{v} == "yes";
}
} // namespace

void configure_drogon_app(const Settings& settings, AuthService& auth_svc, RunService& run_svc, LogService& log_svc, ModuleService& mod_svc,
                          TargetService& target_svc, ConfigService& config_svc, TemplateService& template_svc, ScheduleService& schedule_svc,
                          OtaService& ota_svc, NotificationService& notif_svc, CompareService& cmp_svc)
{
    auto& app = drogon::app();

    const auto& http = settings.network.http_listen;
    std::string host = "0.0.0.0";
    int port = 8080;
    // BUG-119: handle bracketed IPv6 ([::]:8080) and IPv4/host:port.
    if (!http.empty() && http.front() == '[') {
        auto close = http.find(']');
        if (close != std::string::npos) {
            host = http.substr(1, close - 1);
            auto colon = http.find(':', close);
            if (colon != std::string::npos) port = parse_int_param(http.substr(colon + 1), 8080, 1, 65535);
        }
    } else {
        auto colon = http.rfind(':');
        host = (colon != std::string::npos) ? http.substr(0, colon) : "0.0.0.0";
        port = (colon != std::string::npos) ? parse_int_param(http.substr(colon + 1), 8080, 1, 65535) : 8080;
    }
    if (settings.network.tls_enabled()) {
        // SEC-013: serve HTTP over TLS when a cert/key is configured.
        app.addListener(host, port, true, settings.network.tls_cert_path, settings.network.tls_key_path);
        spdlog::info("HTTP TLS enabled");
    } else {
        app.addListener(host, port);
    }

    // SEC-004: configure a single, canonical upload directory so OTA uploads
    // are written where the controller expects them.
    const std::string upload_dir = settings.ota.storage_path + "/uploads";
    std::error_code ec;
    std::filesystem::create_directories(upload_dir, ec);
    app.setUploadPath(upload_dir);
    // BUG-070: bound request body sizes to prevent memory DoS.
    app.setClientMaxBodySize(16 * 1024 * 1024);       // 16 MiB JSON/body
    app.setClientMaxMemoryBodySize(1024 * 1024);       // 1 MiB in-memory (larger spooled)

    app.enableSession(3600, drogon::Cookie::SameSite::kStrict);

    // SRV-002: Drogon cannot auto-instantiate AuthFilter by name (it needs an
    // AuthService&). Register the instance here so every route that lists
    // "AuthFilter" resolves against this instance.
    app.registerFilter(std::make_shared<AuthFilter>(auth_svc));

    // SRV-017: Secure session cookies when the deployment fronts HTTPS.
    const bool secure_cookies = env_bool("ACADIA_COOKIE_SECURE", false);

    int threads = static_cast<int>(settings.concurrency.http_threads);
    app.setThreadNum(threads > 0 ? threads : 4);

    // BUG-061: map AppError subtypes thrown out of handlers to correct HTTP
    // status codes instead of 500 (many controllers do not catch NotFoundError
    // / ValidationError / ConflictError explicitly).
    app.setExceptionHandler([](const std::exception& e, const drogon::HttpRequestPtr& /*req*/,
                               std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
        int code = 500;
        if (dynamic_cast<const NotFoundError*>(&e))
            code = 404;
        else if (dynamic_cast<const ValidationError*>(&e))
            code = 422;
        else if (dynamic_cast<const ConflictError*>(&e))
            code = 409;
        else if (dynamic_cast<const ForbiddenError*>(&e))
            code = 403;
        else if (dynamic_cast<const AuthError*>(&e))
            code = 401;
        else if (dynamic_cast<const ServiceUnavailableError*>(&e))
            code = 503;
        Json::Value err;
        err["error"] = (code == 500) ? std::string{"internal server error"} : std::string{e.what()};
        if (code == 500)
            spdlog::error("unhandled exception: {}", e.what());
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(static_cast<drogon::HttpStatusCode>(code));
        cb(resp);
    });

    app.registerController(std::make_shared<HealthController>());
    app.registerController(std::make_shared<AuthController>(auth_svc, secure_cookies, settings.trusted_proxies));
    app.registerController(std::make_shared<RunsController>(run_svc, config_svc));
    app.registerController(std::make_shared<LogsController>(log_svc));
    app.registerController(std::make_shared<ModulesController>(mod_svc, run_svc, cmp_svc));
    app.registerController(std::make_shared<TargetsController>(target_svc));
    app.registerController(std::make_shared<ConfigsController>(config_svc));
    app.registerController(std::make_shared<OtaController>(ota_svc));
    app.registerController(std::make_shared<NotificationsController>(notif_svc));
    app.registerController(std::make_shared<SchedulesController>(schedule_svc));
    app.registerController(std::make_shared<TemplatesController>(template_svc));
    app.registerController(std::make_shared<AlertsController>());
    app.registerController(std::make_shared<BackupController>(auth_svc, settings.db, settings.backup.dir));
    app.registerController(std::make_shared<SettingsController>());
    app.registerController(std::make_shared<UsersController>(auth_svc));
    app.registerController(std::make_shared<BoardsController>());
    app.registerController(std::make_shared<AuditController>());
    app.registerController(std::make_shared<ThresholdsController>());

    if (!settings.cors_origins.empty()) {
        spdlog::info("CORS configured for: {}", settings.cors_origins);
    }

    // DSH-003: the browser-based Dashboard authenticates with the Server's
    // session cookie (SRV-001 auth). Cross-origin fetches need CORS headers
    // with Allow-Credentials plus OPTIONS preflight handling.
    const auto& allowed = settings.cors_origin_list;
    auto add_cors = [&allowed](const drogon::HttpRequestPtr& req,
                               const drogon::HttpResponsePtr& resp) {
        const std::string origin = req->getHeader("Origin");
        if (origin.empty()) return;
        // SEC-018: never reflect an arbitrary Origin when credentials are
        // enabled.  Only exact allowlist matches get CORS headers; '*' is
        // honoured only without Allow-Credentials.
        bool exact = false;
        bool wildcard = false;
        for (const auto& a : allowed) {
            if (a == "*") wildcard = true;
            else if (a == origin) { exact = true; break; }
        }
        if (exact) {
            resp->addHeader("Access-Control-Allow-Origin", origin);
            resp->addHeader("Access-Control-Allow-Credentials", "true");
            resp->addHeader("Vary", "Origin");
        } else if (wildcard) {
            resp->addHeader("Access-Control-Allow-Origin", "*");
            resp->addHeader("Vary", "Origin");
        }
    };

    // BUG-118: simple per-IP request rate limit for non-login API calls
    // (login has its own stricter throttle in AuthService).
    {
        struct Window { std::chrono::steady_clock::time_point start; int count = 0; };
        auto windows = std::make_shared<std::unordered_map<std::string, Window>>();
        auto mu = std::make_shared<std::mutex>();
        const int limit_per_min = 600;
        app.registerPreRoutingAdvice(
            [windows, mu, limit_per_min](const drogon::HttpRequestPtr& req, drogon::AdviceCallback&& ackCb,
                                         drogon::AdviceChainCallback&& nextCb) {
                if (req->path() == "/api/v1/auth/login") { nextCb(); return; }
                const std::string ip = req->getPeerAddr().toIp();
                auto now = std::chrono::steady_clock::now();
                bool over = false;
                {
                    std::lock_guard<std::mutex> lk(*mu);
                    if (windows->size() > 50000) windows->clear();
                    auto& w = (*windows)[ip];
                    if (now - w.start > std::chrono::seconds(60)) { w.start = now; w.count = 0; }
                    over = (++w.count > limit_per_min);
                }
                if (over) {
                    Json::Value err; err["error"] = "rate limit exceeded";
                    auto r = drogon::HttpResponse::newHttpJsonResponse(err);
                    r->setStatusCode(drogon::k429TooManyRequests);
                    ackCb(r);
                    return;
                }
                nextCb();
            });
    }

    app.registerPreRoutingAdvice(
        [&allowed, add_cors](const drogon::HttpRequestPtr& req,
                             drogon::AdviceCallback&& ackCb,
                             drogon::AdviceChainCallback&& nextCb) {
            if (req->method() == drogon::Options) {
                auto resp = drogon::HttpResponse::newHttpResponse();
                resp->setStatusCode(drogon::k204NoContent);
                resp->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, PATCH, DELETE, OPTIONS");
                resp->addHeader("Access-Control-Allow-Headers", "Authorization, Content-Type");
                resp->addHeader("Access-Control-Max-Age", "600");
                add_cors(req, resp);
                ackCb(resp);
                return;
            }
            nextCb();
        });
    app.registerPostHandlingAdvice(
        [add_cors](const drogon::HttpRequestPtr& req,
                   const drogon::HttpResponsePtr& resp) {
            // BUG-109: structured access log (method, path, status, request id).
            if (req && resp) {
                const std::string rid = req->getHeader("X-Request-Id");
                spdlog::info("http {} {} -> {} req_id={}", req->methodString(), req->path(),
                             static_cast<int>(resp->statusCode()), rid);
                if (!rid.empty())
                    resp->addHeader("X-Request-Id", rid);
            }
            add_cors(req, resp);
            // SEC-019: baseline security response headers.
            resp->addHeader("X-Content-Type-Options", "nosniff");
            resp->addHeader("X-Frame-Options", "DENY");
            resp->addHeader("Referrer-Policy", "no-referrer");
            if (req && req->getHeader("X-Forwarded-Proto") == "https") {
                resp->addHeader("Strict-Transport-Security", "max-age=31536000; includeSubDomains");
            }
        });

    spdlog::info("Drogon configured: {}:{} threads={}", host, port, threads);
}

} // namespace acadia::rest
