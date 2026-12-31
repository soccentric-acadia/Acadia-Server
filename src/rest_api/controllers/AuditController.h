#pragma once
// BUG-112: admin-only audit log read endpoint.
#include "repositories/AuditRepository.h"
#include <drogon/HttpController.h>

namespace acadia::rest
{

class AuditController : public drogon::HttpController<AuditController, false>
{
  public:
    AuditController() = default;

    METHOD_LIST_BEGIN
    ADD_METHOD_TO(AuditController::list, "/api/v1/audit", "AuthFilter", drogon::Get);
    METHOD_LIST_END

    void list(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&);
};

} // namespace acadia::rest
