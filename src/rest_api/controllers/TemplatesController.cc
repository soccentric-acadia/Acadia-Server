#include "rest_api/controllers/TemplatesController.h"
#include "rest_api/HttpErrors.h"
#include "rest_api/AccessControl.h"
#include "util/Errors.h"
#include <drogon/HttpResponse.h>
#include <json/json.h>
#include <sstream>

namespace acadia::rest
{

static Json::Value template_to_json(const Template& t)
{
    Json::Value v;
    v["id"] = t.id;
    v["name"] = t.name;
    v["description"] = t.description;
    v["mode"] = t.mode;
    v["created_at"] = t.created_at;
    v["created_by"] = t.created_by;
    v["is_archived"] = t.is_archived;
    // Embed common_config and modules as parsed JSON objects if available.
    auto parse_json_field = [](const std::string& s, Json::Value& out) {
        if (s.empty())
            return;
        Json::CharReaderBuilder rb;
        std::string errs;
        std::istringstream ss(s);
        Json::parseFromStream(rb, ss, &out, &errs);
    };
    Json::Value cc, mods;
    parse_json_field(t.common_config_json, cc);
    parse_json_field(t.modules_json, mods);
    if (!cc.isNull())
        v["common_config"] = cc;
    if (!mods.isNull())
        v["modules"] = mods;
    return v;
}

TemplatesController::TemplatesController(TemplateService& svc) : svc_(svc)
{
}

void TemplatesController::list(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    bool include_archived = (req->getParameter("archived") == "true");
    auto items = svc_.list(include_archived);
    Json::Value arr{Json::arrayValue};
    for (const auto& t : items)
        arr.append(template_to_json(t));
    Json::Value resp;
    resp["templates"] = arr;
    resp["total"] = static_cast<int>(items.size());
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void TemplatesController::create(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    auto body = req->getJsonObject();
    if (!body) {
        Json::Value err; err["error"] = "invalid json";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k400BadRequest); cb(r); return;
    }
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    Template t;
    {
        t.name = (*body)["name"].asString();
        t.description = (*body)["description"].asString();
        t.mode = (*body)["mode"].asString();
        if (t.mode.empty()) t.mode = "single_shot";
        if (t.name.empty()) {
            Json::Value err; err["error"] = "name is required";
            auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k422UnprocessableEntity); cb(r); return;
        }
        if (!is_valid_mode(t.mode)) {
            Json::Value err; err["error"] = "invalid mode";
            auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k422UnprocessableEntity); cb(r); return;
        }
        // Re-serialize sub-objects as JSON strings for storage.
        Json::FastWriter fw;
        if ((*body).isMember("common_config"))
            t.common_config_json = fw.write((*body)["common_config"]);
        if ((*body).isMember("modules"))
            t.modules_json = fw.write((*body)["modules"]);
    }
    auto created = svc_.create(t, user_id);
    auto resp = drogon::HttpResponse::newHttpJsonResponse(template_to_json(created));
    resp->setStatusCode(drogon::k201Created);
    cb(resp);
}

void TemplatesController::get(const drogon::HttpRequestPtr& /*req*/, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    try {
        auto t = svc_.get(id);
        cb(drogon::HttpResponse::newHttpJsonResponse(template_to_json(t)));
    }
    catch (const NotFoundError& e) {
        Json::Value err;
        err["error"] = e.what();
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k404NotFound);
        cb(resp);
    }
}

void TemplatesController::update(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    auto body = req->getJsonObject();
    Template t = svc_.get(id);
    if (body) {
        Json::FastWriter fw;
        if ((*body).isMember("mode") && !is_valid_mode((*body)["mode"].asString())) {
            Json::Value err; err["error"] = "invalid mode";
            auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k422UnprocessableEntity); cb(r); return;
        }
        if ((*body).isMember("name"))
            t.name = (*body)["name"].asString();
        if ((*body).isMember("description"))
            t.description = (*body)["description"].asString();
        if ((*body).isMember("mode"))
            t.mode = (*body)["mode"].asString();
        if ((*body).isMember("common_config"))
            t.common_config_json = fw.write((*body)["common_config"]);
        if ((*body).isMember("modules"))
            t.modules_json = fw.write((*body)["modules"]);
    }
    auto updated = svc_.update(t, user_id);
    cb(drogon::HttpResponse::newHttpJsonResponse(template_to_json(updated)));
}

void TemplatesController::remove(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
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

void TemplatesController::archive(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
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

void TemplatesController::instantiate(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    // Returns a draft TestConfig JSON derived from this template.
    std::string config_json = svc_.instantiate_to_json(id);
    Json::Value resp;
    resp["config_json"] = config_json;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

} // namespace acadia::rest
