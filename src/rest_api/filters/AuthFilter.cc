#include "rest_api/filters/AuthFilter.h"
#include "util/Errors.h"

#include <drogon/HttpResponse.h>
#include <spdlog/spdlog.h>

#include <json/json.h>

namespace acadia::rest
{

// SRV-013/002: derive the effective role for a bearer token from its scopes.
//   scopes empty        -> legacy full-access token (owner's role)
//   scopes include admin-> admin (if owner is admin)
//   scopes include write-> operator
//   otherwise (read)    -> viewer
// The effective role is never higher than the owner's actual role.
static std::string effective_token_role(const std::string& owner_role, const std::string& scopes)
{
    if (scopes.empty())
        return owner_role; // legacy full-access token
    bool has_write = false, has_admin = false, has_read = false;
    size_t start = 0;
    while (start <= scopes.size()) {
        size_t comma = scopes.find(',', start);
        std::string s = scopes.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        // trim
        s.erase(0, s.find_first_not_of(" \t"));
        s.erase(s.find_last_not_of(" \t") + 1);
        if (s == "admin")
            has_admin = true;
        else if (s == "write")
            has_write = true;
        else if (s == "read")
            has_read = true;
        if (comma == std::string::npos)
            break;
        start = comma + 1;
    }
    (void)has_read;
    std::string scope_role = "viewer";
    if (has_admin && owner_role == "admin")
        scope_role = "admin";
    else if (has_write && (owner_role == "admin" || owner_role == "operator"))
        scope_role = "operator";
    else if (owner_role == "viewer")
        scope_role = "viewer";
    return scope_role;
}

AuthFilter::AuthFilter(AuthService& auth_svc) : auth_svc_(auth_svc)
{
}

void AuthFilter::doFilter(const drogon::HttpRequestPtr& req, drogon::FilterCallback&& failCb, drogon::FilterChainCallback&& nextCb)
{
    // 1. Check Bearer token header.
    std::string auth_header = req->getHeader("Authorization");
    if (!auth_header.empty() && auth_header.rfind("Bearer ", 0) == 0) {
        std::string token = auth_header.substr(7);
        try {
            auto auth = auth_svc_.authenticate_token_scoped(token);
            if (auth) {
                auto user = auth_svc_.get_user(auth->user_id);
                std::string owner_role = user ? user->role : std::string{"viewer"};
                req->getAttributes()->insert("user_id", auth->user_id);
                req->getAttributes()->insert("role", effective_token_role(owner_role, auth->scopes));
                nextCb();
                return;
            }
        }
        catch (const AuthError&) {
        }
    }

    // 2. Check session cookie (SRV-016: persistent DB-backed session) or the
    // in-process Drogon session, then fall through to 401.
    if (auto sc = req->getCookie(AuthService::kSessionCookie); !sc.empty()) {
        try {
            if (auto user_id = auth_svc_.validate_session(sc)) {
                auto user = auth_svc_.get_user(*user_id);
                req->getAttributes()->insert("user_id", *user_id);
                req->getAttributes()->insert("role", user ? user->role : std::string{"viewer"});
                nextCb();
                return;
            }
        }
        catch (const AuthError&) {
        }
    }

    // 3. In-process Drogon session (same-request convenience path).
    auto session = req->getSession();
    if (session) {
        std::string user_id = session->get<std::string>("user_id");
        if (!user_id.empty()) {
            req->getAttributes()->insert("user_id", user_id);
            req->getAttributes()->insert("role", session->get<std::string>("role"));
            nextCb();
            return;
        }
    }

    // Not authenticated.
    Json::Value err_body;
    err_body["error"] = "Unauthorized";
    auto resp = drogon::HttpResponse::newHttpJsonResponse(err_body);
    resp->setStatusCode(drogon::k401Unauthorized);
    failCb(resp);
}

} // namespace acadia::rest
