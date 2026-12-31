#include "repositories/NotificationRepository.h"
#include "db/DbClient.h"

#include <drogon/orm/DbClient.h>

namespace acadia
{

namespace
{
Notification row_to_notif(const drogon::orm::Row& r)
{
    return Notification{r["id"].as<std::string>(), r["kind"].as<std::string>(), r["payload"].as<std::string>(),
                        r["read_at"].isNull() ? "" : r["read_at"].as<std::string>(), r["created_at"].as<std::string>(),
                        r["user_id"].isNull() ? "" : r["user_id"].as<std::string>()};
}
} // namespace

Notification NotificationRepository::create(const std::string& kind, const std::string& payload_json, const std::string& user_id)
{
    auto db = db::get_db_client();
    auto rows = db->execSqlSync("INSERT INTO notifications (kind, payload, user_id)"
                                " VALUES ($1, $2::JSONB, $3::UUID)"
                                " RETURNING id,  kind,  payload::TEXT,  read_at::TEXT,  created_at::TEXT,  user_id::TEXT",
                                kind.c_str(), payload_json.empty() ? "{}" : payload_json.c_str(),
                                user_id.empty() ? nullptr : user_id.c_str());
    return row_to_notif(rows[0]);
}

std::vector<Notification> NotificationRepository::list(const NotificationFilter& f)
{
    // BUG-014: clamp LIMIT/OFFSET before interpolating into SQL.
    constexpr int kMaxLimit = 1000;
    constexpr int kMaxOffset = 10000000;
    int lim = f.limit < 0 ? 0 : (f.limit > kMaxLimit ? kMaxLimit : f.limit);
    int off = f.offset < 0 ? 0 : (f.offset > kMaxOffset ? kMaxOffset : f.offset);

    auto db = db::get_db_client();
    std::string sql = "SELECT id, kind, payload::TEXT, read_at::TEXT, created_at::TEXT, user_id::TEXT"
                      " FROM notifications WHERE 1=1";
    if (f.unread_only)
        sql += " AND read_at IS NULL";
    sql += " ORDER BY created_at DESC LIMIT $1 OFFSET $2";
    if (!f.user_id.empty()) {
        sql = "SELECT id, kind, payload::TEXT, read_at::TEXT, created_at::TEXT, user_id::TEXT"
              " FROM notifications WHERE 1=1";
        if (f.unread_only) sql += " AND read_at IS NULL";
        sql += " AND (user_id = $3::UUID OR user_id IS NULL) ORDER BY created_at DESC LIMIT $1 OFFSET $2";
        auto rows = db->execSqlSync(sql, lim, off, f.user_id.c_str());
        std::vector<Notification> out;
        for (const auto& r : rows) out.push_back(row_to_notif(r));
        return out;
    }
    auto rows = db->execSqlSync(sql, lim, off);
    std::vector<Notification> out;
    for (const auto& r : rows)
        out.push_back(row_to_notif(r));
    return out;
}

void NotificationRepository::mark_read(const std::string& id, const std::string& user_id)
{
    auto db = db::get_db_client();
    if (user_id.empty()) {
        db->execSqlSync("UPDATE notifications SET read_at=NOW() WHERE id=$1::UUID", id.c_str());
    } else {
        db->execSqlSync("UPDATE notifications SET read_at=NOW() WHERE id=$1::UUID AND (user_id=$2::UUID OR user_id IS NULL)",
                        id.c_str(), user_id.c_str());
    }
}

void NotificationRepository::mark_all_read(const std::string& user_id)
{
    auto db = db::get_db_client();
    if (user_id.empty()) {
        db->execSqlSync("UPDATE notifications SET read_at=NOW() WHERE read_at IS NULL");
    } else {
        db->execSqlSync("UPDATE notifications SET read_at=NOW() WHERE read_at IS NULL AND (user_id=$1::UUID OR user_id IS NULL)",
                        user_id.c_str());
    }
}

int64_t NotificationRepository::unread_count(const std::string& user_id)
{
    auto db = db::get_db_client();
    if (user_id.empty()) {
        auto rows = db->execSqlSync("SELECT COUNT(*) FROM notifications WHERE read_at IS NULL");
        return rows[0][0].as<int64_t>();
    }
    auto rows = db->execSqlSync("SELECT COUNT(*) FROM notifications WHERE read_at IS NULL AND (user_id=$1::UUID OR user_id IS NULL)",
                                user_id.c_str());
    return rows[0][0].as<int64_t>();
}

} // namespace acadia
