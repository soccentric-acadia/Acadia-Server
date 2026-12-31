#include "rest_api/controllers/ThresholdsController.h"
#include "rest_api/AccessControl.h"
#include "rest_api/HttpErrors.h"
#include <drogon/HttpResponse.h>
#include <json/json.h>

namespace acadia::rest
{

namespace
{
Json::Value rule_to_json(const ThresholdRule& r)
{
    Json::Value v;
    v["id"] = r.id;
    v["module_id"] = r.module_id;
    v["test_id"] = r.test_id;
    v["metric_key"] = r.metric_key;
    v["op"] = r.op;
    v["value_json"] = r.value_json;
    return v;
}
} // namespace

void ThresholdsController::list(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    std::string module_id = req->getParameter("module_id");
    std::string test_id = req->getParameter("test_id");
    Json::Value arr{Json::arrayValue};
    for (const auto& r : svc_.list_rules(module_id, test_id))
        arr.append(rule_to_json(r));
    Json::Value resp;
    resp["thresholds"] = arr;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void ThresholdsController::create(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;
    auto body = req->getJsonObject();
    if (!body) {
        Json::Value err; err["error"] = "invalid json";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k400BadRequest); cb(r); return;
    }
    std::string module_id = (*body)["module_id"].asString();
    std::string test_id = (*body).get("test_id", "").asString();
    std::string metric_key = (*body)["metric_key"].asString();
    std::string op = (*body)["op"].asString();
    static const std::set<std::string> kOps = {"GT", "LT", "GE", "LE", "EQ", "NE"};
    if (module_id.empty() || metric_key.empty() || !kOps.count(op) || !(*body).isMember("value_json")) {
        Json::Value err; err["error"] = "module_id, metric_key, valid op and value_json required";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k422UnprocessableEntity); cb(r); return;
    }
    try {
        auto rule = svc_.create_rule(module_id, test_id, metric_key, op, (*body)["value_json"]);
        auto r = drogon::HttpResponse::newHttpJsonResponse(rule_to_json(rule));
        r->setStatusCode(drogon::k201Created);
        cb(r);
    }
    catch (const std::exception& e) {
        Json::Value err; err["error"] = e.what();
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k409Conflict); cb(r);
    }
}

void ThresholdsController::remove(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;
    svc_.delete_rule(id);
    Json::Value resp;
    resp["ok"] = true;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

} // namespace acadia::rest
