#pragma once
// BUG-113: threshold rule HTTP API (thresholds table).
#include "services/ThresholdService.h"
#include <drogon/HttpController.h>

namespace acadia::rest
{

class ThresholdsController : public drogon::HttpController<ThresholdsController, false>
{
  public:
    ThresholdsController() = default;

    METHOD_LIST_BEGIN
    ADD_METHOD_TO(ThresholdsController::list, "/api/v1/thresholds", "AuthFilter", drogon::Get);
    ADD_METHOD_TO(ThresholdsController::create, "/api/v1/thresholds", "AuthFilter", drogon::Post);
    ADD_METHOD_TO(ThresholdsController::remove, "/api/v1/thresholds/{id}", "AuthFilter", drogon::Delete);
    METHOD_LIST_END

    void list(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&);
    void create(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&);
    void remove(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);

  private:
    ThresholdService svc_;
};

} // namespace acadia::rest
