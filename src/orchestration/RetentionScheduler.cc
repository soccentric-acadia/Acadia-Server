#include "orchestration/RetentionScheduler.h"
#include "repositories/RunRepository.h"
#include "db/DbClient.h"
#include <drogon/orm/DbClient.h>

#include <spdlog/spdlog.h>

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace acadia
{

RetentionScheduler::RetentionScheduler(RunService& run_svc, int max_age_days, std::chrono::seconds interval)
    : run_svc_(run_svc), max_age_days_(max_age_days), interval_(interval)
{
}

RetentionScheduler::~RetentionScheduler()
{
    stop();
}

void RetentionScheduler::start()
{
    if (running_.exchange(true))
        return; // already running
    thread_ = std::thread(&RetentionScheduler::run_loop, this);
    spdlog::info("RetentionScheduler started (max_age_days={})", max_age_days_);
}

void RetentionScheduler::stop()
{
    if (!running_.exchange(false))
        return;
    if (thread_.joinable())
        thread_.join();
}

void RetentionScheduler::run_loop()
{
    // Do an immediate sweep on startup, then repeat at interval_.
    while (running_.load()) {
        sweep();
        // Sleep in short bursts so we can respond to stop() promptly.
        auto deadline = std::chrono::steady_clock::now() + interval_;
        while (running_.load() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::seconds(5));
        }
    }
}

void RetentionScheduler::sweep()
{
    // BUG-043: read retention_days from app_settings (set via the settings API);
    // fall back to the constructor default if the row is missing.
    int days = max_age_days_;
    int max_results = 0;
    try {
        auto db = db::get_db_client();
        auto rows = db->execSqlSync("SELECT key, value FROM app_settings WHERE key IN ('retention_days','max_run_results')");
        for (const auto& r : rows) {
            std::string k = r["key"].as<std::string>();
            std::string v = r["value"].as<std::string>();
            try {
                if (k == "retention_days") days = std::stoi(v);
                else if (k == "max_run_results") max_results = std::stoi(v);
            } catch (...) {}
        }
    } catch (const std::exception&) {
    }
    if (days <= 0)
        return; // retention disabled

    // Build cutoff timestamp string: now - max_age_days_ in ISO-8601 UTC.
    auto now = std::chrono::system_clock::now();
    auto cutoff = now - std::chrono::hours(24 * days);
    std::time_t cutoff_t = std::chrono::system_clock::to_time_t(cutoff);
    std::ostringstream oss;
    oss << std::put_time(std::gmtime(&cutoff_t), "%Y-%m-%dT%H:%M:%SZ");
    std::string cutoff_str = oss.str();

    // BUG-044: select by ended_at and always fetch from offset 0 (deleting
    // rows shifts pages, so an incrementing offset would skip runs).
    int deleted = 0;
    while (true) {
        RunFilter f;
        f.ended_before = cutoff_str;
        f.limit = 200;
        f.offset = 0;
        auto runs = run_svc_.list_runs(f);
        bool progressed = false;
        for (const auto& r : runs) {
            if (r.baseline_flag)
                continue; // never delete baselines
            const std::string& s = r.status;
            if (s != "completed" && s != "failed" && s != "cancelled")
                continue;
            try {
                run_svc_.delete_run(r.id, "system");
                ++deleted;
                progressed = true;
            }
            catch (const std::exception& ex) {
                spdlog::warn("RetentionScheduler: failed to delete run {}: {}", r.id, ex.what());
            }
        }
        if (!progressed || runs.empty())
            break;
    }

    // BUG-043: max_run_results — cap total kept runs (keep newest); 0 = unlimited.
    if (max_results > 0) {
        RunFilter all;
        all.limit = 1000000;
        all.offset = 0;
        auto runs = run_svc_.list_runs(all);
        if (static_cast<int>(runs.size()) > max_results) {
            for (size_t i = max_results; i < runs.size(); ++i) {
                if (runs[i].baseline_flag) continue;
                try { run_svc_.delete_run(runs[i].id, "system"); ++deleted; } catch (...) {}
            }
        }
    }

    // BUG-110: also prune old logs/notifications/audit rows and expired sessions.
    try {
        auto db = db::get_db_client();
        db->execSqlSync("DELETE FROM log_entries WHERE timestamp < NOW() - ($1 || ' days')::interval", std::to_string(days).c_str());
        db->execSqlSync("DELETE FROM notifications WHERE created_at < NOW() - ($1 || ' days')::interval", std::to_string(days).c_str());
        db->execSqlSync("DELETE FROM audit_log WHERE created_at < NOW() - ($1 || ' days')::interval", std::to_string(days).c_str());
        db->execSqlSync("DELETE FROM sessions WHERE expires_at < NOW()");
        db->execSqlSync("DELETE FROM api_tokens WHERE expires_at IS NOT NULL AND expires_at < NOW()");
    } catch (const std::exception& e) {
        spdlog::warn("RetentionScheduler: cleanup of time-series tables failed: {}", e.what());
    }

    if (deleted > 0) {
        spdlog::info("RetentionScheduler: deleted {} run(s) older than {} days", deleted, days);
    }
}

} // namespace acadia
