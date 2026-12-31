#include "rest_api/controllers/AuditController.h"
#include "rest_api/AccessControl.h"
#include "rest_api/HttpErrors.h"
#include <drogon/HttpResponse.h>
#include <json/json.h>

namespace acadia::rest
{

void AuditController::list(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    if (!has_role(req, {"admin"})) {
        Json::Value err;
        err["error"] = "Forbidden: admin role required";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k403Forbidden);
        cb(r);
        return;
    }
    AuditFilter f;
    f.user_id = req->getParameter("user_id");
    f.action = req->getParameter("action");
    f.target_type = req->getParameter("target_type");
    f.from_ts = req->getParameter("from");
    f.to_ts = req->getParameter("to");
    f.limit = parse_int_param(req->getParameter("limit"), 100, 0, 1000);
    f.offset = parse_int_param(req->getParameter("offset"), 0, 0, 1000000);

    AuditRepository repo;
    Json::Value arr{Json::arrayValue};
    for (const auto& e : repo.list(f)) {
        Json::Value v;
        v["id"] = e.id;
        v["user_id"] = e.user_id;
        v["action"] = e.action;
        v["target_type"] = e.target_type;
        v["target_id"] = e.target_id;
        v["metadata"] = e.metadata_json;
        v["created_at"] = e.created_at;
        arr.append(v);
    }
    Json::Value resp;
    resp["entries"] = arr;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

} // namespace acadia::rest
