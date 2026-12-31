#include "repositories/RateLimitRepository.h"
#include "db/DbClient.h"

#include <drogon/orm/DbClient.h>
#include <spdlog/spdlog.h>

namespace acadia
{

bool RateLimitRepository::allow_login_ip(const std::string& ip, int limit)
{
    try {
        auto db = db::get_db_client();
        // Atomic upsert: reset the window if older than 60s, else increment.
        auto rows = db->execSqlSync(
            "INSERT INTO rate_limits (bucket_key, bucket_kind, count, window_start) "
            "VALUES ($1, 'ip_login', 1, NOW()) "
            "ON CONFLICT (bucket_key, bucket_kind) DO UPDATE SET "
            "  count = CASE WHEN rate_limits.window_start < NOW() - INTERVAL '60 seconds' THEN 1 ELSE rate_limits.count + 1 END, "
            "  window_start = CASE WHEN rate_limits.window_start < NOW() - INTERVAL '60 seconds' THEN NOW() ELSE rate_limits.window_start END, "
            "  updated_at = NOW() "
            "RETURNING count",
            ip.c_str());
        if (rows.empty())
            return true;
        return rows[0]["count"].as<int>() <= limit;
    }
    catch (const std::exception& e) {
        spdlog::warn("rate_limit: db error, failing open: {}", e.what());
        return true; // fail open if DB unavailable
    }
}

bool RateLimitRepository::is_locked(const std::string& username)
{
    try {
        auto db = db::get_db_client();
        auto rows = db->execSqlSync(
            "SELECT locked_until > NOW() AS locked FROM rate_limits "
            "WHERE bucket_key = $1 AND bucket_kind = 'user_login'",
            username.c_str());
        if (rows.empty())
            return false;
        return rows[0]["locked"].as<bool>();
    }
    catch (const std::exception& e) {
        spdlog::warn("rate_limit: db error: {}", e.what());
        return false;
    }
}

void RateLimitRepository::record_failure(const std::string& username, int threshold, int lock_seconds)
{
    try {
        auto db = db::get_db_client();
        db->execSqlSync(
            "INSERT INTO rate_limits (bucket_key, bucket_kind, count, window_start) "
            "VALUES ($1, 'user_login', 1, NOW()) "
            "ON CONFLICT (bucket_key, bucket_kind) DO UPDATE SET "
            "  count = rate_limits.count + 1, "
            "  locked_until = CASE WHEN rate_limits.count + 1 >= $2 THEN NOW() + ($3 * INTERVAL '1 second') ELSE rate_limits.locked_until END, "
            "  updated_at = NOW()",
            username.c_str(), threshold, std::to_string(lock_seconds).c_str());
    }
    catch (const std::exception& e) {
        spdlog::warn("rate_limit: db error recording failure: {}", e.what());
    }
}

void RateLimitRepository::clear_failures(const std::string& username)
{
    try {
        auto db = db::get_db_client();
        db->execSqlSync("DELETE FROM rate_limits WHERE bucket_key = $1 AND bucket_kind = 'user_login'", username.c_str());
    }
    catch (const std::exception& e) {
        spdlog::warn("rate_limit: db error clearing failures: {}", e.what());
    }
}

} // namespace acadia
