#pragma once
// rest_api/controllers/UsersController.h — SEC-024: admin-only user management.
#include "services/AuthService.h"
#include <drogon/HttpController.h>

namespace acadia::rest
{

class UsersController : public drogon::HttpController<UsersController, false>
{
  public:
    explicit UsersController(AuthService& auth) : auth_(auth) {}

    METHOD_LIST_BEGIN
    ADD_METHOD_TO(UsersController::list, "/api/v1/users", "AuthFilter", drogon::Get);
    ADD_METHOD_TO(UsersController::create, "/api/v1/users", "AuthFilter", drogon::Post);
    ADD_METHOD_TO(UsersController::set_role, "/api/v1/users/{id}/role", "AuthFilter", drogon::Put);
    ADD_METHOD_TO(UsersController::reset_password, "/api/v1/users/{id}/password", "AuthFilter", drogon::Put);
    ADD_METHOD_TO(UsersController::remove, "/api/v1/users/{id}", "AuthFilter", drogon::Delete);
    METHOD_LIST_END

    void list(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&);
    void create(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&);
    void set_role(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
    void reset_password(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
    void remove(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);

  private:
    AuthService& auth_;
};

} // namespace acadia::rest
