#include "rest_api/controllers/NotificationsController.h"
#include "rest_api/AccessControl.h"
#include <drogon/HttpResponse.h>
#include <json/json.h>

namespace acadia::rest
{

NotificationsController::NotificationsController(NotificationService& svc) : svc_(svc)
{
}

void NotificationsController::list(const drogon::HttpRequestPtr& /*req*/, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    NotificationFilter f;
    auto items = svc_.list(f);
    Json::Value arr{Json::arrayValue};
    for (const auto& n : items) {
        Json::Value v;
        v["id"] = n.id;
        v["kind"] = n.kind;
        v["payload"] = n.payload_json;
        v["read"] = !n.read_at.empty();
        arr.append(v);
    }
    Json::Value resp;
    resp["notifications"] = arr;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void NotificationsController::mark_read(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    svc_.mark_read(id);
    Json::Value resp;
    resp["ok"] = true;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void NotificationsController::mark_all(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    svc_.mark_all_read();
    Json::Value resp;
    resp["ok"] = true;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void NotificationsController::unread_count(const drogon::HttpRequestPtr& /*req*/, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    Json::Value resp;
    resp["count"] = static_cast<Json::Int64>(svc_.unread_count());
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

} // namespace acadia::rest
