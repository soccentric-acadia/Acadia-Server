#pragma once
// util/JsonPayload.h — SEC-008: safe JSON payload builders for audit/notification
// documents.  All payloads are constructed with jsoncpp so special characters
// in user-controlled identifiers/error messages can never break or inject into
// the stored JSONB document.
#include "util/Errors.h"

#include <json/json.h>

#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace acadia::util
{

// Build a flat JSON object from (key, value) pairs.  Values are treated as
// strings and escaped by jsoncpp.
inline std::string json_object(std::initializer_list<std::pair<std::string, std::string>> kv)
{
    Json::Value v(Json::objectValue);
    for (const auto& [k, val] : kv)
        v[k] = val;
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    return Json::writeString(w, v);
}

} // namespace acadia::util
