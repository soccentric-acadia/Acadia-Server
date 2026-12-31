#include "rest_api/controllers/TargetsController.h"
#include "rest_api/AccessControl.h"
#include "util/Errors.h"
#include <drogon/HttpResponse.h>
#include <json/json.h>

namespace acadia::rest
{

TargetsController::TargetsController(TargetService& svc) : svc_(svc)
{
}

static Json::Value board_to_json(const Board& b)
{
    Json::Value v;
    v["id"] = b.id;
    v["name"] = b.name;
    v["hostname"] = b.hostname;
    v["model"] = b.model;
    v["status"] = b.status;
    v["first_seen"] = b.first_seen;
    v["last_seen"] = b.last_seen;
    v["os_version"] = b.os_version;
    v["hal_version"] = b.hal_version;
    v["client_version"] = b.client_version;
    return v;
}

void TargetsController::get_board(const drogon::HttpRequestPtr& /*req*/, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    try {
        auto b = svc_.get_board();
        if (!b) {
            Json::Value err;
            err["error"] = "no board registered";
            auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
            resp->setStatusCode(drogon::k404NotFound);
            cb(resp);
            return;
        }
        cb(drogon::HttpResponse::newHttpJsonResponse(board_to_json(*b)));
    }
    catch (const NotFoundError& e) {
        Json::Value err;
        err["error"] = e.what();
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k404NotFound);
        cb(resp);
    }
}

void TargetsController::register_board(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    auto body = req->getJsonObject();
    Board b;
    if (body) {
        b.name = (*body)["name"].asString();
        b.hostname = (*body)["hostname"].asString();
        b.model = (*body)["model"].asString();
        b.os_version = (*body)["os_version"].asString();
        b.hal_version = (*body)["hal_version"].asString();
        b.client_version = (*body)["client_version"].asString();
    }
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    if (b.name.empty()) {
        Json::Value err; err["error"] = "name is required";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k422UnprocessableEntity); cb(r); return;
    }
    try {
        auto created = svc_.register_board(b, user_id);
        auto resp = drogon::HttpResponse::newHttpJsonResponse(board_to_json(created));
        resp->setStatusCode(drogon::k201Created);
        cb(resp);
    }
    catch (const ConflictError& e) {
        Json::Value err; err["error"] = e.what();
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k409Conflict); cb(r);
    }
}

void TargetsController::update_board(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    // BUG-038: load the existing board so we update its id (the old code
    // passed an empty id) and only overwrite fields supplied in the body.
    auto existing = svc_.get_board();
    if (!existing) {
        Json::Value err;
        err["error"] = "no board registered";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k404NotFound);
        cb(r);
        return;
    }
    Board b = *existing;
    if (auto body = req->getJsonObject()) {
        if (body->isMember("name")) b.name = (*body)["name"].asString();
        if (body->isMember("hostname")) b.hostname = (*body)["hostname"].asString();
        if (body->isMember("model")) b.model = (*body)["model"].asString();
        if (body->isMember("os_version")) b.os_version = (*body)["os_version"].asString();
        if (body->isMember("hal_version")) b.hal_version = (*body)["hal_version"].asString();
        if (body->isMember("client_version")) b.client_version = (*body)["client_version"].asString();
    }
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    svc_.update_board_by_id(b, user_id);
    auto updated = svc_.get_board();
    if (updated) {
        cb(drogon::HttpResponse::newHttpJsonResponse(board_to_json(*updated)));
    } else {
        cb(drogon::HttpResponse::newHttpJsonResponse(Json::Value{}));
    }
}

void TargetsController::heartbeat(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    auto board = svc_.get_board();
    if (board) {
        svc_.heartbeat(board->id, "online");
        // BUG-038: partial version update only — never wipe name/tags.
        if (auto body = req->getJsonObject()) {
            std::string os_v = (*body)["os_version"].asString();
            std::string hal_v = (*body)["hal_version"].asString();
            std::string cli_v = (*body)["client_version"].asString();
            if (!os_v.empty() || !hal_v.empty() || !cli_v.empty()) {
                svc_.update_versions(board->id, os_v, hal_v, cli_v);
            }
        }
    }
    Json::Value resp;
    resp["ok"] = true;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void TargetsController::delete_board(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    try {
        svc_.remove_board(user_id);
        Json::Value resp;
        resp["ok"] = true;
        cb(drogon::HttpResponse::newHttpJsonResponse(resp));
    }
    catch (const NotFoundError& e) {
        Json::Value err;
        err["error"] = e.what();
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k404NotFound);
        cb(resp);
    }
}

} // namespace acadia::rest
