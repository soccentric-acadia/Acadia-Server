#include "repositories/BatchDedupeRepository.h"
#include "db/DbClient.h"

#include <drogon/orm/DbClient.h>
#include <spdlog/spdlog.h>

namespace acadia
{

bool BatchDedupeRepository::claim(const std::string& run_id, int64_t batch_seq)
{
    try {
        auto db = db::get_db_client();
        auto rows = db->execSqlSync(
            "INSERT INTO batch_dedupe (run_id, batch_seq) VALUES ($1::UUID, $2) "
            "ON CONFLICT (run_id, batch_seq) DO NOTHING RETURNING batch_seq",
            run_id.c_str(), batch_seq);
        return !rows.empty();
    }
    catch (const std::exception& e) {
        // On DB error fall back to "new" so we do not silently drop data.
        spdlog::warn("batch_dedupe: claim error run_id={} seq={}: {}", run_id, batch_seq, e.what());
        return true;
    }
}

} // namespace acadia
