#pragma once
// rest_api/HttpErrors.h — SEC-028: shared request-validation helpers.
#include "util/Uuid.h"

#include <drogon/HttpRequest.h>
#include <drogon/HttpResponse.h>
#include <json/json.h>

#include <functional>
#include <string>

namespace acadia::rest
{

// If `id` is not a well-formed UUID, answer 400 and return true.
inline bool invalid_uuid(const std::string& id, std::function<void(const drogon::HttpResponsePtr&)>&& cb)
{
    if (acadia::util::is_valid_uuid(id))
        return false;
    Json::Value err;
    err["error"] = "invalid id (expected UUID)";
    auto resp = drogon::HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(drogon::k400BadRequest);
    cb(resp);
    return true;
}

} // namespace acadia::rest
