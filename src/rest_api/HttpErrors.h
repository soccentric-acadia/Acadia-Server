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

// BUG-013: parse an integer query parameter safely, clamping to [min,max].
// Returns `def` if the string is empty or not a valid integer.
inline int parse_int_param(const std::string& raw, int def, int min = 0, int max = 1000)
{
    if (raw.empty())
        return def;
    try {
        long v = std::stol(raw);
        if (v < min) v = min;
        if (v > max) v = max;
        return static_cast<int>(v);
    }
    catch (const std::exception&) {
        return def;
    }
}

// BUG-013: parse a double query parameter safely, returning `def` on error.
inline double parse_double_param(const std::string& raw, double def)
{
    if (raw.empty())
        return def;
    try {
        return std::stod(raw);
    }
    catch (const std::exception&) {
        return def;
    }
}

// BUG-062: valid config/template mode values (matches DB CHECK enum).
inline bool is_valid_mode(const std::string& m)
{
    return m == "single_shot" || m == "long_term" || m == "monitoring" || m == "event_based";
}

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
