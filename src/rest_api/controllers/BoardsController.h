#pragma once
// BUG-037: expose the durable boards table (gRPC-registered boards) via REST.
#include "repositories/BoardRepository.h"
#include <drogon/HttpController.h>

namespace acadia::rest
{

class BoardsController : public drogon::HttpController<BoardsController, false>
{
  public:
    BoardsController() = default;

    METHOD_LIST_BEGIN
    ADD_METHOD_TO(BoardsController::list, "/api/v1/boards", "AuthFilter", drogon::Get);
    ADD_METHOD_TO(BoardsController::get, "/api/v1/boards/{id}", "AuthFilter", drogon::Get);
    METHOD_LIST_END

    void list(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&);
    void get(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
};

} // namespace acadia::rest
