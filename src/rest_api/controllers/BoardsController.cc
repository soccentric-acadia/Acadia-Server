#include "rest_api/controllers/BoardsController.h"
#include <drogon/HttpResponse.h>
#include <json/json.h>

namespace acadia::rest
{

namespace
{
Json::Value record_to_json(const BoardRecord& b)
{
    Json::Value v;
    v["id"] = b.id;
    v["client_version"] = b.client_version;
    v["first_seen_at"] = b.first_seen_at;
    v["last_seen_at"] = b.last_seen_at;
    v["overall_state"] = b.overall_state;
    v["spool_bytes"] = static_cast<Json::Int64>(b.last_spool_bytes);
    v["spool_cap"] = static_cast<Json::Int64>(b.last_spool_cap);
    v["spool_pressure"] = b.last_spool_pressure;
    v["active_run_id"] = b.active_run_id;
    v["active_run_state"] = b.active_run_state;
    v["last_active_seq"] = static_cast<Json::Int64>(b.last_active_seq);
    return v;
}
} // namespace

void BoardsController::list(const drogon::HttpRequestPtr& /*req*/, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    BoardRepository repo;
    Json::Value arr{Json::arrayValue};
    for (const auto& b : repo.list())
        arr.append(record_to_json(b));
    Json::Value resp;
    resp["boards"] = arr;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void BoardsController::get(const drogon::HttpRequestPtr& /*req*/, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    BoardRepository repo;
    auto b = repo.get(id);
    if (!b) {
        Json::Value err;
        err["error"] = "board not found";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k404NotFound);
        cb(r);
        return;
    }
    cb(drogon::HttpResponse::newHttpJsonResponse(record_to_json(*b)));
}

} // namespace acadia::rest
