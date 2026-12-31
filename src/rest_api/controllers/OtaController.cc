#include "rest_api/controllers/OtaController.h"
#include "rest_api/HttpErrors.h"
#include "rest_api/AccessControl.h"
#include "util/Errors.h"
#include <drogon/HttpResponse.h>
#include <drogon/MultiPart.h>
#include <json/json.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>

namespace acadia::rest
{

OtaController::OtaController(OtaService& svc) : svc_(svc)
{
}

// SRV-007: OTA mutations require admin or operator; viewer is read-only.
static bool denied(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    if (has_role(req, {"admin", "operator"}))
        return false;
    Json::Value err;
    err["error"] = "Forbidden: admin or operator role required";
    auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(drogon::k403Forbidden);
    cb(resp);
    return true;
}

// SRV-026: reduce an operator/filename to a safe basename whitelist, so a
// crafted "../../etc/passwd" can never escape the upload directory.
static std::string safe_artifact_name(const std::string& raw)
{
    std::string base = raw;
    const auto slash = base.find_last_of("/\\");
    if (slash != std::string::npos) base = base.substr(slash + 1);
    std::string out;
    for (char c : base) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (ok) out += c;
    }
    // Strip leading dots (never allow hidden files / relative markers).
    out.erase(0, out.find_first_not_of('.'));
    return out;
}

static Json::Value ota_to_json(const OtaUpgrade& u)
{
    Json::Value v;
    v["id"] = u.id;
    v["status"] = u.status;
    v["progress"] = u.progress;
    v["artifact_path"] = u.artifact_path;
    v["artifact_hash"] = u.artifact_hash;
    v["from_version"] = u.from_version;
    v["to_version"] = u.to_version;
    v["created_at"] = u.created_at;
    v["ended_at"] = u.ended_at;
    return v;
}

void OtaController::list(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // BUG-074: paginate.
    int limit = parse_int_param(req->getParameter("limit"), 100, 0, 1000);
    int offset = parse_int_param(req->getParameter("offset"), 0, 0, 1000000);
    auto upgrades = svc_.list(limit, offset);
    Json::Value arr{Json::arrayValue};
    for (const auto& u : upgrades)
        arr.append(ota_to_json(u));
    Json::Value resp;
    resp["upgrades"] = arr;
    cb(drogon::HttpResponse::newHttpJsonResponse(resp));
}

void OtaController::get(const drogon::HttpRequestPtr& /*req*/, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    try {
        cb(drogon::HttpResponse::newHttpJsonResponse(ota_to_json(svc_.get(id))));
    }
    catch (const NotFoundError& e) {
        Json::Value err;
        err["error"] = e.what();
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k404NotFound);
        cb(resp);
    }
}

void OtaController::upload(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    // SRV-007: role gate.
    if (denied(req, std::move(cb)))
        return;

    // SEC-005: bound the total multipart body size (default 256 MiB).
    static constexpr std::size_t kMaxUploadBytes = 256u * 1024u * 1024u;
    if (req->bodyLength() > kMaxUploadBytes) {
        Json::Value err;
        err["error"] = "upload too large";
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k413RequestEntityTooLarge);
        cb(resp);
        return;
    }

    // Multipart upload: parse the multipart body to extract the uploaded file.
    drogon::MultiPartParser mp;
    if (mp.parse(req) != 0 || mp.getFiles().empty()) {
        Json::Value err;
        err["error"] = "no file uploaded";
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k400BadRequest);
        cb(resp);
        return;
    }
    const auto& f = mp.getFiles()[0];
    // SRV-026: sanitize the client-supplied filename to a basename whitelist
    // before it is used to build a server-side path.
    std::string name = safe_artifact_name(f.getFileName());
    // SRV-027: validate the artifact kind — only signed SWUpdate images.
    {
        std::string lower = name;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        if (name.empty() || lower.size() <= 4 || lower.substr(lower.size() - 4) != ".swu") {
            Json::Value err;
            err["error"] = "only .swu artifacts are accepted";
            auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
            resp->setStatusCode(drogon::k400BadRequest);
            cb(resp);
            return;
        }
    }

    // SEC-004: use a unique server-side temp name and check the save result.
    const std::string upload_dir = drogon::app().getUploadPath();
    const std::string uniq = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
                             std::to_string(reinterpret_cast<std::uintptr_t>(req.get()));
    const std::string tmp_name = "ota_" + uniq + "_" + name;
    const std::string saved_path = upload_dir + "/" + tmp_name;
    if (f.saveAs(saved_path) != 0) {
        Json::Value err;
        err["error"] = "failed to store uploaded artifact";
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k500InternalServerError);
        cb(resp);
        return;
    }

    // SEC-003: optional detached signature part (field/file named 'signature'
    // or filename ending .sig). When a signing key is configured OtaService
    // requires it and rejects unsigned artifacts.
    std::string signature_path;
    for (const auto& part : mp.getFiles()) {
        std::string pname = part.getFileName();
        std::string lower_pname = pname;
        std::transform(lower_pname.begin(), lower_pname.end(), lower_pname.begin(), ::tolower);
        if (&part != &f && (lower_pname.size() > 4 && lower_pname.substr(lower_pname.size() - 4) == ".sig")) {
            signature_path = upload_dir + "/ota_" + uniq + ".sig";
            if (part.saveAs(signature_path) != 0) {
                signature_path.clear();
                break;
            }
            break;
        }
    }

    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    try {
        auto upgrade = svc_.accept_artifact(name, saved_path, user_id, signature_path);
        cb(drogon::HttpResponse::newHttpJsonResponse(ota_to_json(upgrade)));
    }
    catch (const std::exception& e) {
        // Clean up temp files on rejection.
        std::error_code ec;
        std::filesystem::remove(saved_path, ec);
        if (!signature_path.empty())
            std::filesystem::remove(signature_path, ec);
        Json::Value err;
        err["error"] = e.what();
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k400BadRequest);
        cb(resp);
    }
}

void OtaController::remove(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    if (denied(req, std::move(cb)))
        return;
    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    try {
        svc_.remove(id, user_id);
        Json::Value resp; resp["ok"] = true;
        cb(drogon::HttpResponse::newHttpJsonResponse(resp));
    }
    catch (const NotFoundError& e) {
        Json::Value err; err["error"] = e.what();
        auto r = drogon::HttpResponse::newHttpJsonResponse(err); r->setStatusCode(drogon::k404NotFound); cb(r);
    }
}

void OtaController::trigger(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    // SRV-007: role gate.
    if (denied(req, std::move(cb)))
        return;

    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    // BUG-002: target board may be supplied in the JSON body or ?board_id=.
    std::string board_id = req->getParameter("board_id");
    if (auto body = req->getJsonObject(); body && (*body).isMember("board_id"))
        board_id = (*body)["board_id"].asString();
    try {
        auto upgrade = svc_.trigger_upgrade(id, user_id, board_id);
        cb(drogon::HttpResponse::newHttpJsonResponse(ota_to_json(upgrade)));
    }
    catch (const std::exception& e) {
        Json::Value err;
        err["error"] = e.what();
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(drogon::k400BadRequest);
        cb(resp);
    }
}

void OtaController::artifact(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    // IVV-020: serve the uploaded .swu to the device. The sha256 query must
    // match the stored artifact_hash (the device got the URL + hash in OtaUpdate).
    auto send_err = [&cb](const char* msg, drogon::HttpStatusCode code) {
        Json::Value err;
        err["error"] = msg;
        auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(code);
        cb(resp);
    };
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    OtaUpgrade u;
    try {
        u = svc_.get(id);
    } catch (const std::exception&) {
        send_err("not found", drogon::k404NotFound);
        return;
    }
    const std::string given = req->getParameter("sha256");
    if (given.empty() || given != u.artifact_hash) {
        send_err("sha256 mismatch", drogon::k403Forbidden);
        return;
    }
    if (u.artifact_path.empty()) {
        send_err("artifact path missing", drogon::k404NotFound);
        return;
    }
    auto resp = drogon::HttpResponse::newFileResponse(u.artifact_path);
    resp->addHeader("X-Acadia-Sha256", u.artifact_hash);
    cb(resp);
}

void OtaController::rollback(const drogon::HttpRequestPtr& req, std::function<void(const drogon::HttpResponsePtr&)>&& cb, std::string id)
{
    if (invalid_uuid(id, std::function<void(const drogon::HttpResponsePtr&)>(cb))) return;
    // SRV-007: role gate.
    if (denied(req, std::move(cb)))
        return;

    std::string user_id = req->getAttributes()->get<std::string>("user_id");
    auto rb = svc_.rollback(id, user_id);
    cb(drogon::HttpResponse::newHttpJsonResponse(ota_to_json(rb)));
}

} // namespace acadia::rest
