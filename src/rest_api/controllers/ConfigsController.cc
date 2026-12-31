#include "rest_api/controllers/ConfigsController.h"
#include "rest_api/HttpErrors.h"
#include "rest_api/AccessControl.h"
#include "util/Errors.h"
#include <drogon/HttpResponse.h>
#include <json/json.h>

namespace acadia::rest
{

ConfigsController::ConfigsController(ConfigService& svc) : svc_(svc)
{
}

static Json::Value cfg_to_json(const TestConfig& c)
{
    Json::Value v;
    v["id"] = c.id;
    v["name"] = c.name;
    v["description"] = c.description;
    v["mode"] = c.mode;
    // BUG-063: return parsed JSON objects (consistent with TemplatesController).
    auto parse = [](const std::string& s, const Json::Value& def) {
        if (s.empty()) return def;
        Json::CharReaderBuilder rb; Json::Value out; std::string errs; std::istringstream ss(s);
        if (!Json::parseFromStream(rb, ss, &out, &errs)) return def;
        return out;
    };
    v["common_config"] = parse(c.common_config_json, Json::Value(Json::objectValue));
    v["modules"] = parse(c.modules_json, Json::Value(Json::arrayValue));
    v["archived"] = c.is_archived;
    v["created_at"] = c.created_at;
    return v;
}

void ConfigsController::list(const drogon::HttpRequestPtr& /*req*/, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    auto cfgs = svc_.list();
    Json::Value arr{Json::arrayValue};
    for (const auto& c : cfgs)
        arr.append(cfg_to_json(c));
    Json::Value resp;
    resp["configs"] = arr;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void ConfigsController::create(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    auto body = req->getJsonObject();
    if (!body) {
        Json::Value err; err["error"] = "invalid json";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k400BadRequest); cb(r); return;
    }
    TestConfig c;
    c.name = (*body)["name"].asString();
    c.description = (*body)["description"].asString();
    c.mode = (*body)["mode"].asString();
    if (c.mode.empty()) c.mode = "single_shot";
    if (c.name.empty()) {
        Json::Value err; err["error"] = "name is required";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k422UnprocessableEntity); cb(r); return;
    }
    if (!is_valid_mode(c.mode)) {
        Json::Value err; err["error"] = "invalid mode";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k422UnprocessableEntity); cb(r); return;
    }
    c.common_config_json = (*body).isMember("common_config") ? (*body)["common_config"].toStyledString() : "{}";
    c.modules_json = (*body).isMember("modules") ? (*body)["modules"].toStyledString() : "[]";
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    auto created = svc_.create(c, user_id);
    cb(drogon::HttpResponse::newHttpJsonResponse(cfg_to_json(created)));
}

void ConfigsController::get(const drogon::HttpRequestPtr& /*req*/, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    try {
        auto c = svc_.get(id);
        cb(drogon::HttpResponse::newHttpJsonResponse(cfg_to_json(c)));
    }
    catch (const NotFoundError& e) {
        Json::Value err;
        err["error"] = e.what();
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k404NotFound);
        cb(resp);
    }
}

void ConfigsController::update(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    auto body = req->getJsonObject();
    if (!body) {
        Json::Value err; err["error"] = "invalid json";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k400BadRequest); cb(r); return;
    }
    // BUG-062: merge with existing row so omitted fields are not wiped.
    TestConfig c = svc_.get(id);
    c.id = id;
    if ((*body).isMember("name")) c.name = (*body)["name"].asString();
    if ((*body).isMember("description")) c.description = (*body)["description"].asString();
    if ((*body).isMember("mode")) c.mode = (*body)["mode"].asString();
    if (!is_valid_mode(c.mode)) {
        Json::Value err; err["error"] = "invalid mode";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k422UnprocessableEntity); cb(r); return;
    }
    if ((*body).isMember("common_config")) c.common_config_json = (*body)["common_config"].toStyledString();
    if ((*body).isMember("modules")) c.modules_json = (*body)["modules"].toStyledString();
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    auto updated = svc_.update(c, user_id);
    cb(drogon::HttpResponse::newHttpJsonResponse(cfg_to_json(updated)));
}

void ConfigsController::remove(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    svc_.remove(id, user_id);
    Json::Value resp;
    resp["ok"] = true;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void ConfigsController::archive(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    svc_.archive(id, user_id);
    Json::Value resp;
    resp["ok"] = true;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

} // namespace acadia::rest
