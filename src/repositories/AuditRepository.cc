#include "repositories/AuditRepository.h"
#include "db/DbClient.h"
#include "util/Uuid.h"

#include <drogon/orm/DbClient.h>

namespace acadia
{

void AuditRepository::log(const std::string& user_id, const std::string& action, const std::string& target_type, const std::string& target_id,
                          const std::string& metadata_json)
{
    auto db = db::get_db_client();
    // BUG-008: system actors such as "system", "scheduler" and "heartbeat" are
    // not UUIDs; binding them to a ::UUID column threw a DB error.  Treat any
    // non-UUID actor as a system action (NULL user_id).
    const char* actor = (!user_id.empty() && util::is_valid_uuid(user_id)) ? user_id.c_str() : nullptr;
    db->execSqlSync("INSERT INTO audit_log (user_id, action, target_type, target_id, metadata)"
                    " VALUES ($1::UUID, $2, $3, $4, $5::JSONB)",
                    actor, action.c_str(), target_type.c_str(), target_id.c_str(),
                    metadata_json.empty() ? "{}" : metadata_json.c_str());
}

std::vector<AuditEntry> AuditRepository::list(const AuditFilter& f)
{
    // BUG-014: clamp LIMIT/OFFSET before interpolating into SQL.
    constexpr int kMaxLimit = 1000;
    constexpr int kMaxOffset = 10000000;
    int lim = f.limit < 0 ? 0 : (f.limit > kMaxLimit ? kMaxLimit : f.limit);
    int off = f.offset < 0 ? 0 : (f.offset > kMaxOffset ? kMaxOffset : f.offset);

    auto db = db::get_db_client();
    std::ostringstream sql;
    std::vector<std::string> params;
    int p = 1;

    sql << "SELECT id, user_id::TEXT, action, target_type, target_id,"
           "  metadata::TEXT, created_at::TEXT"
           " FROM audit_log WHERE 1=1";

    if (!f.user_id.empty()) {
        sql << " AND user_id=$" << p++ << "::UUID";
        params.push_back(f.user_id);
    }
    if (!f.action.empty()) {
        sql << " AND action=$" << p++;
        params.push_back(f.action);
    }
    if (!f.target_type.empty()) {
        sql << " AND target_type=$" << p++;
        params.push_back(f.target_type);
    }
    if (!f.from_ts.empty()) {
        sql << " AND created_at>=$" << p++;
        params.push_back(f.from_ts);
    }
    if (!f.to_ts.empty()) {
        sql << " AND created_at<=$" << p++;
        params.push_back(f.to_ts);
    }

    sql << " ORDER BY created_at DESC LIMIT " << lim << " OFFSET " << off;
    auto rows = [&]() -> drogon::orm::Result {
        switch (params.size()) {
        case 0:
            return db->execSqlSync(sql.str());
        case 1:
            return db->execSqlSync(sql.str(), params[0].c_str());
        case 2:
            return db->execSqlSync(sql.str(), params[0].c_str(), params[1].c_str());
        case 3:
            return db->execSqlSync(sql.str(), params[0].c_str(), params[1].c_str(), params[2].c_str());
        case 4:
            return db->execSqlSync(sql.str(), params[0].c_str(), params[1].c_str(), params[2].c_str(), params[3].c_str());
        default:
            return db->execSqlSync(sql.str(), params[0].c_str(), params[1].c_str(), params[2].c_str(), params[3].c_str(), params[4].c_str());
        }
    }();

    std::vector<AuditEntry> out;
    for (const auto& r : rows) {
        out.push_back({r["id"].as<std::string>(), r["user_id"].isNull() ? "" : r["user_id"].as<std::string>(), r["action"].as<std::string>(),
                       r["target_type"].as<std::string>(), r["target_id"].as<std::string>(), r["metadata"].as<std::string>(),
                       r["created_at"].as<std::string>()});
    }
    return out;
}

} // namespace acadia
