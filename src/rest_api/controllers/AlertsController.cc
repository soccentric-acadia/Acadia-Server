// rest_api/controllers/AlertsController.cc
// CRUD for alert_rules backed by Drogon's DbClient (PostgreSQL). Persists
// rules to the alert_rules table (migration 0008) so list/get/update/remove
// return real stored data. Evaluation of thresholds happens in RunService.

#include "rest_api/controllers/AlertsController.h"
#include "rest_api/HttpErrors.h"
#include "rest_api/AccessControl.h"
#include "db/DbClient.h"
#include <drogon/HttpResponse.h>
#include <drogon/orm/DbClient.h>
#include <json/json.h>
#include <optional>
#include <spdlog/spdlog.h>
#include <set>
#include <string>

namespace acadia::rest
{

namespace
{

// Build the JSON representation of an alert rule from a Drogon result row.
Json::Value rule_from_row(const drogon::orm::Result::value_type& row)
{
    Json::Value v;
    v["id"] = row["id"].as<std::string>();
    v["module_id"] = row["module_id"].as<std::string>();
    v["field_path"] = row["field_path"].as<std::string>();
    v["operator"] = row["operator"].as<std::string>();
    v["threshold"] = row["threshold"].as<double>();
    v["severity"] = row["severity"].as<std::string>();
    v["enabled"] = row["enabled"].as<bool>();
    v["created_at"] = row["created_at"].as<std::string>();
    return v;
}

// Load a rule by id. Returns nullopt if absent.
std::optional<Json::Value> load_rule(const std::string& id)
{
    auto db = acadia::db::get_db_client(); // SRV-069: use the process DbClient, not the unconfigured app-level client
    if (!db)
        return std::nullopt;
    try {
        auto r = db->execSqlSync("SELECT id, module_id, field_path, operator, threshold, severity, "
                                 "enabled, created_at FROM alert_rules WHERE id=$1",
                                 id);
        if (r.empty())
            return std::nullopt;
        return rule_from_row(r[0]);
    }
    catch (const std::exception&) {
        return std::nullopt;
    }
}

} // namespace

void AlertsController::list(const drogon::HttpRequestPtr& /*req*/, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    Json::Value resp;
    auto db = acadia::db::get_db_client(); // SRV-069: use the process DbClient, not the unconfigured app-level client
    if (!db) {
        Json::Value err;
        err["error"] = "database unavailable";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k500InternalServerError);
        cb(r);
        return;
    }
    try {
        auto result = db->execSqlSync("SELECT id, module_id, field_path, operator, threshold, severity, "
                                      "enabled, created_at FROM alert_rules ORDER BY created_at DESC");
        Json::Value rules = Json::arrayValue;
        for (const auto& row : result)
            rules.append(rule_from_row(row));
        resp["rules"] = rules;
        resp["total"] = static_cast<int>(rules.size());
        cb(drogon::HttpResponse::newHttpJsonResponse(resp));
    }
    catch (const std::exception& e) {
        Json::Value err;
        spdlog::error("alerts: database error: {}", e.what());
        err["error"] = "database error";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k500InternalServerError);
        cb(r);
    }
}

void AlertsController::create(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    auto body = req->getJsonObject();
    if (!body) {
        Json::Value err;
        err["error"] = "invalid json";
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k400BadRequest);
        cb(resp);
        return;
    }
    // Validate required fields.
    for (const char* f : {"module_id", "field_path", "operator", "threshold"}) {
        if (!(*body).isMember(f) || (*body)[f].isNull()) {
            Json::Value err;
            err["error"] = std::string("missing field: ") + f;
            auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
            resp->setStatusCode(drogon::k422UnprocessableEntity);
            cb(resp);
            return;
        }
    }
    const std::string operator_val = (*body)["operator"].asString();
    static const std::set<std::string> kOps = {">", "<", ">=", "<=", "=="};
    if (kOps.find(operator_val) == kOps.end()) {
        Json::Value err;
        err["error"] = "invalid operator (allowed: > < >= <= ==)";
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k422UnprocessableEntity);
        cb(resp);
        return;
    }
    const std::string severity = (*body).get("severity", "warning").asString();
    if (severity != "info" && severity != "warning" && severity != "critical") {
        Json::Value err;
        err["error"] = "invalid severity (allowed: info warning critical)";
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k422UnprocessableEntity);
        cb(resp);
        return;
    }

    auto db = acadia::db::get_db_client(); // SRV-069: use the process DbClient, not the unconfigured app-level client
    if (!db) {
        Json::Value err;
        err["error"] = "database unavailable";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k500InternalServerError);
        cb(r);
        return;
    }
    try {
        // BUG-076: attribute the rule to the authenticated user.
        std::string actor = req->getAttributes()->get<std::string>("user_id");
        auto result = db->execSqlSync("INSERT INTO alert_rules (module_id, field_path, operator, threshold, "
                                      "severity, enabled, created_by) VALUES ($1,$2,$3,$4,$5,$6,$7::UUID) "
                                      "RETURNING id, module_id, field_path, operator, threshold, severity, "
                                      "enabled, created_at",
                                      (*body)["module_id"].asString(), (*body)["field_path"].asString(), operator_val, (*body)["threshold"].asDouble(),
                                      severity, (*body).get("enabled", true).asBool(), actor.empty() ? nullptr : actor.c_str());
        if (result.empty()) {
            Json::Value err;
            err["error"] = "insert failed";
            auto r = drogon::HttpResponse::newHttpJsonResponse(err);
            r->setStatusCode(drogon::k500InternalServerError);
            cb(r);
            return;
        }
        auto resp = drogon::HttpResponse::newHttpJsonResponse(rule_from_row(result[0]));
        resp->setStatusCode(drogon::k201Created);
        cb(resp);
    }
    catch (const std::exception& e) {
        Json::Value err;
        spdlog::error("alerts: database error: {}", e.what());
        err["error"] = "database error";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k500InternalServerError);
        cb(r);
    }
}

void AlertsController::get(const drogon::HttpRequestPtr& /*req*/, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    auto rule = load_rule(id);
    if (!rule) {
        Json::Value err;
        err["error"] = "not found";
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k404NotFound);
        cb(resp);
        return;
    }
    cb(drogon::HttpResponse::newHttpJsonResponse(*rule));
}

void AlertsController::update(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    auto body = req->getJsonObject();
    if (!body) {
        Json::Value err;
        err["error"] = "invalid json";
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k400BadRequest);
        cb(resp);
        return;
    }
    if (!load_rule(id)) {
        Json::Value err;
        err["error"] = "not found";
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k404NotFound);
        cb(resp);
        return;
    }
    auto db = acadia::db::get_db_client(); // SRV-069: use the process DbClient, not the unconfigured app-level client
    if (!db) {
        Json::Value err;
        err["error"] = "database unavailable";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k500InternalServerError);
        cb(r);
        return;
    }

    // BUG-035: validate operator/severity on update and bind typed values so a
    // FLOAT column doesn't receive a text parameter.
    static const std::set<std::string> kOps = {">", "<", ">=", "<=", "=="};
    if (body->isMember("operator") && !kOps.count((*body)["operator"].asString())) {
        Json::Value err; err["error"] = "invalid operator";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k422UnprocessableEntity); cb(r); return;
    }
    if (body->isMember("severity")) {
        std::string sv = (*body)["severity"].asString();
        if (sv != "info" && sv != "warning" && sv != "critical") {
            Json::Value err; err["error"] = "invalid severity";
            auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k422UnprocessableEntity); cb(r); return;
        }
    }

    try {
        std::vector<std::string> sets;
        struct Param { bool is_num; std::string s; double d; };
        std::vector<Param> params;
        auto add_str = [&](const char* col, const std::string& value) { sets.push_back(col); params.push_back({false, value, 0}); };
        auto add_num = [&](const char* col, double value) { sets.push_back(col); params.push_back({true, "", value}); };
        auto add_bool = [&](const char* col, bool value) { sets.push_back(col); params.push_back({false, value ? "true" : "false", 0}); };
        if (body->isMember("module_id")) add_str("module_id", (*body)["module_id"].asString());
        if (body->isMember("field_path")) add_str("field_path", (*body)["field_path"].asString());
        if (body->isMember("operator")) add_str("operator", (*body)["operator"].asString());
        if (body->isMember("threshold")) add_num("threshold", (*body)["threshold"].asDouble());
        if (body->isMember("severity")) add_str("severity", (*body)["severity"].asString());
        if (body->isMember("enabled")) add_bool("enabled", (*body)["enabled"].asBool());

        if (sets.empty()) {
            cb(drogon::HttpResponse::newHttpJsonResponse(*load_rule(id)));
            return;
        }
        std::string sql = "UPDATE alert_rules SET ";
        for (size_t i = 0; i < sets.size(); ++i) {
            if (i) sql += ", ";
            sql += sets[i] + " = $" + std::to_string(i + 1);
        }
        sql += ", updated_at = NOW() WHERE id = $" + std::to_string(sets.size() + 1);
        sql += " RETURNING id, module_id, field_path, operator, threshold, severity, enabled, created_at";
        auto binder = *db << sql;
        for (const auto& pv : params) {
            if (pv.is_num) binder << pv.d; else binder << pv.s;
        }
        binder << id;
        binder << drogon::orm::Mode::Blocking;
        drogon::orm::Result result(nullptr);
        binder >> [&result](const drogon::orm::Result& r) { result = r; };
        binder.exec();
        if (result.empty()) {
            Json::Value err; err["error"] = "not found";
            auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
            resp->setStatusCode(drogon::k404NotFound);
            cb(resp);
            return;
        }
        cb(drogon::HttpResponse::newHttpJsonResponse(rule_from_row(result[0])));
    }

    catch (const std::exception& e) {
        Json::Value err;
        spdlog::error("alerts: database error: {}", e.what());
        err["error"] = "database error";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k500InternalServerError);
        cb(r);
    }
}

void AlertsController::remove(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    // SRV-007: RBAC — mutations require "admin", "operator".
    if (forbidden(req, std::move(cb), {"admin", "operator"}))
        return;

    auto db = acadia::db::get_db_client(); // SRV-069: use the process DbClient, not the unconfigured app-level client
    if (!db) {
        Json::Value err;
        err["error"] = "database unavailable";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k500InternalServerError);
        cb(r);
        return;
    }
    try {
        auto result = db->execSqlSync("DELETE FROM alert_rules WHERE id=$1", id);
        if (result.affectedRows() == 0) {
            Json::Value err;
            err["error"] = "not found";
            auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
            resp->setStatusCode(drogon::k404NotFound);
            cb(resp);
            return;
        }
        Json::Value resp;
        resp["ok"] = true;
        cb(drogon::HttpResponse::newHttpJsonResponse(resp));
    }
    catch (const std::exception& e) {
        Json::Value err;
        spdlog::error("alerts: database error: {}", e.what());
        err["error"] = "database error";
        auto r = drogon::HttpResponse::newHttpJsonResponse(err);
        r->setStatusCode(drogon::k500InternalServerError);
        cb(r);
    }
}

} // namespace acadia::rest
