#include "rest_api/controllers/NotificationsController.h"
#include "rest_api/AccessControl.h"
#include "rest_api/HttpErrors.h"
#include <drogon/HttpResponse.h>
#include <json/json.h>

namespace acadia::rest
{

NotificationsController::NotificationsController(NotificationService& svc) : svc_(svc)
{
}

void NotificationsController::list(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    NotificationFilter f;
    // BUG-036/095: scope to the caller and bound the page.
    f.user_id = req->getAttributes()->get<std::string>("user_id");
    f.limit = parse_int_param(req->getParameter("limit"), 50, 0, 500);
    f.offset = parse_int_param(req->getParameter("offset"), 0, 0, 100000);
    f.unread_only = req->getParameter("unread") == "true";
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
    // BUG-036: per-user read state — any authenticated user may mark their own.
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    svc_.mark_read(id, user_id);
    Json::Value resp;
    resp["ok"] = true;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void NotificationsController::mark_all(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    svc_.mark_all_read(user_id);
    Json::Value resp;
    resp["ok"] = true;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void NotificationsController::unread_count(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    Json::Value resp;
    resp["count"] = static_cast<Json::Int64>(svc_.unread_count(user_id));
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

} // namespace acadia::rest
