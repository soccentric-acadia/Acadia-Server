#include "rest_api/controllers/AuthController.h"
#include "util/Errors.h"
#include "rest_api/HttpErrors.h"
#include <drogon/HttpResponse.h>
#include <json/json.h>
#include <spdlog/spdlog.h>

#include <chrono>

namespace acadia::rest
{

// SEC-009: client-IP resolution that only trusts X-Forwarded-For when the
// immediate peer matches a configured trusted-proxy entry (exact IP match).
std::string AuthController::resolve_client_ip(const drogon::HttpRequestPtr& req) const
{
    const std::string peer = req->getPeerAddr().toIp();
    bool trusted = false;
    for (const auto& tp : trusted_proxies_) {
        if (tp == peer) {
            trusted = true;
            break;
        }
    }
    if (trusted) {
        // X-Forwarded-For: client, proxy1, proxy2 — take the left-most (client).
        std::string xff = req->getHeader("X-Forwarded-For");
        if (!xff.empty()) {
            auto comma = xff.find(',');
            std::string client = (comma == std::string::npos) ? xff : xff.substr(0, comma);
            client.erase(0, client.find_first_not_of(" \t"));
            client.erase(client.find_last_not_of(" \t") + 1);
            if (!client.empty())
                return client;
        }
    }
    return peer;
}

static Json::Value err_json(const std::string& msg)
{
    Json::Value v;
    v["error"] = msg;
    return v;
}

void AuthController::login(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    auto body = req->getJsonObject();
    if (!body) {
        cb(drogon::HttpResponse::newHttpJsonResponse(err_json("invalid json")));
        return;
    }
    auto username = (*body)["username"].asString();
    auto password = (*body)["password"].asString();
    try {
        auto result = svc_.login(username, password, resolve_client_ip(req));
        if (!result) {
            auto resp = drogon::HttpResponse::newHttpJsonResponse(err_json("invalid credentials"));
            resp->setStatusCode(drogon::k401Unauthorized);
            cb(resp);
            return;
        }
        // SEC-010: the in-process Drogon session is no longer used for auth
        // (AuthFilter trusts only the DB-backed session/token), so no stale
        // role is stored here.
        // SRV-016/017: persistent, DB-backed session presented as an
        // HttpOnly + SameSite cookie that survives restarts and works across
        // instances; Secure is set when the deployment serves HTTPS
        // (ACADIA_COOKIE_SECURE=1, e.g. behind a TLS reverse proxy).
        drogon::Cookie cookie{AuthService::kSessionCookie, result->session_token};
        cookie.setPath("/");
        cookie.setMaxAge(AuthService::kSessionLifetimeSec);
        cookie.setSameSite(drogon::Cookie::SameSite::kStrict);
        cookie.setHttpOnly(true);
        cookie.setSecure(cookie_secure_);
        Json::Value body_out;
        body_out["user_id"] = result->user.id;
        body_out["username"] = result->user.username;
        body_out["role"] = result->user.role;
        auto json_resp = drogon::HttpResponse::newHttpJsonResponse(body_out);
        json_resp->addCookie(std::move(cookie));
        cb(json_resp);
    }
    catch (const AuthError& e) {
        // BUG-012: distinguish policy/validation errors (400) from wrong
        // current password (401) and not-found (404).
        std::string msg = e.what();
        auto code = drogon::k400BadRequest;
        if (msg.find("incorrect current password") != std::string::npos)
            code = drogon::k401Unauthorized;
        else if (msg.find("not found") != std::string::npos)
            code = drogon::k404NotFound;
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err_json(msg));
        resp->setStatusCode(code);
        cb(resp);
    }
}

void AuthController::logout(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // SRV-016: drop the persistent session server-side and clear the cookie.
    if (auto sc = req->getCookie(AuthService::kSessionCookie); !sc.empty()) {
        svc_.delete_session(sc);
    }
    // SEC-012: if a bearer token was presented, revoke it too.
    std::string auth_header = req->getHeader("Authorization");
    if (auth_header.rfind("Bearer ", 0) == 0) {
        svc_.revoke_token_by_plaintext(auth_header.substr(7));
    }
    if (auto session = req->getSession())
        session->clear();
    Json::Value body_out;
    body_out["ok"] = true;
    auto json_resp = drogon::HttpResponse::newHttpJsonResponse(body_out);
    drogon::Cookie expired{AuthService::kSessionCookie, ""};
    expired.setPath("/");
    expired.setMaxAge(-1); // expired
    expired.setHttpOnly(true);
    expired.setSecure(cookie_secure_);
    json_resp->addCookie(std::move(expired));
    cb(json_resp);
}

void AuthController::logout_all(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    svc_.logout_all(user_id);
    if (auto session = req->getSession())
        session->clear();
    Json::Value body_out;
    body_out["ok"] = true;
    auto json_resp = drogon::HttpResponse::newHttpJsonResponse(body_out);
    drogon::Cookie expired{AuthService::kSessionCookie, ""};
    expired.setPath("/");
    expired.setMaxAge(-1);
    expired.setHttpOnly(true);
    expired.setSecure(cookie_secure_);
    json_resp->addCookie(std::move(expired));
    cb(json_resp);
}

void AuthController::create_token(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    auto body = req->getJsonObject();
    std::string label = body ? (*body)["label"].asString() : "default";
    // SRV-013: optional ttl_hours + scopes in the request body.
    std::optional<std::chrono::system_clock::time_point> exp;
    std::string scopes;
    if (body) {
        if ((*body).isMember("ttl_hours") && (*body)["ttl_hours"].asInt() > 0) {
            exp = std::chrono::system_clock::now() + std::chrono::hours{(*body)["ttl_hours"].asInt()};
        }
        scopes = (*body)["scopes"].asString();
    }
    // SEC-026: validate scopes and never allow a caller to request a scope
    // beyond their own role (prevents self-escalation once scopes are enforced).
    const std::string caller_role = req->getAttributes()->get<std::string>("role");
    {
        std::string cleaned;
        size_t start = 0;
        while (start <= scopes.size()) {
            size_t comma = scopes.find(',', start);
            std::string s = scopes.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            s.erase(0, s.find_first_not_of(" \t"));
            s.erase(s.find_last_not_of(" \t") + 1);
            if (s == "admin" && caller_role != "admin") {
                // ignore — cannot grant admin scope
            } else if (s == "write" && caller_role == "viewer") {
                // ignore — viewer cannot grant write scope
            } else if (s == "read" || s == "write" || s == "admin") {
                if (!cleaned.empty()) cleaned += ",";
                cleaned += s;
            }
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        scopes = cleaned;
    }
    auto [token_rec, token_str] = svc_.create_api_token(user_id, label, exp, scopes);
    Json::Value resp;
    resp["token"] = token_str; // only shown once
    resp["id"] = token_rec.id;
    resp["label"] = token_rec.name;
    resp["expires_at"] = token_rec.expires_at;
    resp["scopes"] = token_rec.scopes;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void AuthController::list_tokens(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    auto tokens = svc_.list_tokens(user_id);
    Json::Value arr{Json::arrayValue};
    for (const auto& t : tokens) {
        Json::Value v;
        v["id"] = t.id;
        v["label"] = t.name;
        arr.append(v);
    }
    Json::Value resp;
    resp["tokens"] = arr;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}


void AuthController::revoke_token(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    try {
        svc_.revoke_token(id, user_id);
        Json::Value resp;
        resp["ok"] = true;
        cb(drogon::HttpResponse::newHttpJsonResponse(resp));
    }
    catch (const AuthError& e) {
        // BUG-011: map ownership/not-found AuthError to 403/404 rather than 500.
        std::string msg = e.what();
        auto code = (msg.find("not found") != std::string::npos) ? drogon::k404NotFound : drogon::k403Forbidden;
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err_json(msg));
        resp->setStatusCode(code);
        cb(resp);
    }
}

void AuthController::change_password(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    auto body = req->getJsonObject();
    if (!body) {
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err_json("invalid json"));
        resp->setStatusCode(drogon::k400BadRequest);
        cb(resp);
        return;
    }
    std::string old_password = (*body)["current_password"].asString();
    std::string new_password = (*body)["new_password"].asString();
    try {
        svc_.change_password(user_id, old_password, new_password);
        // BUG-096: all sessions were invalidated; issue a fresh one for the caller
        // so they are not logged out by their own password change.
        std::string new_token = svc_.issue_session(user_id);
        Json::Value resp;
        resp["ok"] = true;
        auto json_resp = drogon::HttpResponse::newHttpJsonResponse(resp);
        drogon::Cookie cookie{AuthService::kSessionCookie, new_token};
        cookie.setPath("/");
        cookie.setMaxAge(AuthService::kSessionLifetimeSec);
        cookie.setSameSite(drogon::Cookie::SameSite::kStrict);
        cookie.setHttpOnly(true);
        cookie.setSecure(cookie_secure_);
        json_resp->addCookie(std::move(cookie));
        cb(json_resp);
    }
    catch (const AuthError& e) {
        // BUG-012: distinguish policy/validation errors (400) from wrong
        // current password (401) and not-found (404).
        std::string msg = e.what();
        auto code = drogon::k400BadRequest;
        if (msg.find("incorrect current password") != std::string::npos)
            code = drogon::k401Unauthorized;
        else if (msg.find("not found") != std::string::npos)
            code = drogon::k404NotFound;
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err_json(msg));
        resp->setStatusCode(code);
        cb(resp);
    }
}

} // namespace acadia::rest
