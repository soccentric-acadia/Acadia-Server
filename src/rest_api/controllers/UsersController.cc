#include "rest_api/controllers/UsersController.h"
#include "rest_api/HttpErrors.h"
#include "rest_api/AccessControl.h"
#include "util/Errors.h"
#include <drogon/HttpResponse.h>
#include <json/json.h>

namespace acadia::rest
{

namespace
{
Json::Value user_to_json(const User& u)
{
    Json::Value v;
    v["id"] = u.id;
    v["username"] = u.username;
    v["role"] = u.role;
    v["created_at"] = u.created_at;
    return v;
}
} // namespace

void UsersController::list(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // SEC-024: admin-only.
    if (!has_role(req, {"admin"})) {
        Json::Value err;
        err["error"] = "Forbidden: admin role required";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k403Forbidden);
        cb(r);
        return;
    }
    Json::Value arr{Json::arrayValue};
    for (const auto& u : auth_.list_users())
        arr.append(user_to_json(u));
    Json::Value resp;
    resp["users"] = arr;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void UsersController::create(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    if (!has_role(req, {"admin"})) {
        Json::Value err;
        err["error"] = "Forbidden: admin role required";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k403Forbidden);
        cb(r);
        return;
    }
    auto body = req->getJsonObject();
    if (!body) {
        Json::Value err;
        err["error"] = "invalid json";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k400BadRequest);
        cb(r);
        return;
    }
    try {
        auto u = auth_.create_user((*body)["username"].asString(), (*body)["password"].asString(), (*body)["role"].asString());
        auto r = drogon::HttpResponse::newHttpJsonResponse(user_to_json(u));
        r->setStatusCode(drogon::k201Created);
        cb(r);
    }
    catch (const AuthError& e) {
        Json::Value err;
        err["error"] = e.what();
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k400BadRequest);
        cb(r);
    }
    catch (const ConflictError& e) {
        Json::Value err;
        err["error"] = e.what();
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k409Conflict);
        cb(r);
    }
}

void UsersController::set_role(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    if (!has_role(req, {"admin"})) {
        Json::Value err;
        err["error"] = "Forbidden: admin role required";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k403Forbidden);
        cb(r);
        return;
    }
    auto body = req->getJsonObject();
    std::string role = body ? (*body)["role"].asString() : "";
    std::string actor = req->getAttributes()->get<std::string>("user_id");
    try {
        auth_.set_user_role(id, role, actor);
        Json::Value resp;
        resp["ok"] = true;
        cb(drogon::HttpResponse::newHttpJsonResponse(resp));
    }
    catch (const AuthError& e) {
        Json::Value err;
        err["error"] = e.what();
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k400BadRequest);
        cb(r);
    }
}

void UsersController::reset_password(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (!has_role(req, {"admin"})) {
        Json::Value err; err["error"] = "Forbidden: admin role required";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k403Forbidden); cb(r); return;
    }
    auto body = req->getJsonObject();
    std::string new_pw = body ? (*body)["password"].asString() : "";
    std::string actor = req->getAttributes()->get<std::string>("user_id");
    try {
        auth_.admin_reset_password(id, new_pw, actor);
        Json::Value resp; resp["ok"] = true;
        cb(drogon::HttpResponse::newHttpJsonResponse(resp));
    }
    catch (const AuthError& e) {
        std::string msg = e.what();
        auto code = (msg.find("not found") != std::string::npos) ? drogon::k404NotFound : drogon::k400BadRequest;
        Json::Value err; err["error"] = msg;
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(code); cb(r);
    }
}

void UsersController::remove(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    if (!has_role(req, {"admin"})) {
        Json::Value err;
        err["error"] = "Forbidden: admin role required";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k403Forbidden);
        cb(r);
        return;
    }
    std::string actor = req->getAttributes()->get<std::string>("user_id");
    try {
        auth_.delete_user(id, actor);
        Json::Value resp;
        resp["ok"] = true;
        cb(drogon::HttpResponse::newHttpJsonResponse(resp));
    }
    catch (const AuthError& e) {
        Json::Value err;
        err["error"] = e.what();
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k404NotFound);
        cb(r);
    }
}

} // namespace acadia::rest
