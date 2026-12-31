#pragma once
// rest_api/controllers/RunsController.h
#include "services/ConfigService.h"
#include "services/RunService.h"
#include <drogon/HttpController.h>

namespace acadia::rest
{

class RunsController : public drogon::HttpController<RunsController, false>
{
  public:
    explicit RunsController(RunService& svc, ConfigService& cfg_svc);

    METHOD_LIST_BEGIN
    ADD_METHOD_TO(RunsController::list, "/api/v1/runs", "AuthFilter", drogon::Get);
    ADD_METHOD_TO(RunsController::create, "/api/v1/runs", "AuthFilter", drogon::Post);
    ADD_METHOD_TO(RunsController::get, "/api/v1/runs/{id}", "AuthFilter", drogon::Get);
    ADD_METHOD_TO(RunsController::cancel, "/api/v1/runs/{id}/cancel", "AuthFilter", drogon::Post);
    ADD_METHOD_TO(RunsController::pause, "/api/v1/runs/{id}/pause", "AuthFilter", drogon::Post);
    ADD_METHOD_TO(RunsController::resume, "/api/v1/runs/{id}/resume", "AuthFilter", drogon::Post);
    ADD_METHOD_TO(RunsController::results, "/api/v1/runs/{id}/results", "AuthFilter", drogon::Get);
    ADD_METHOD_TO(RunsController::events, "/api/v1/runs/{id}/events", "AuthFilter", drogon::Get);
    // IVV-027: /stream is the same live-run SSE endpoint (Dashboard live view alias).
    ADD_METHOD_TO(RunsController::events, "/api/v1/runs/{id}/stream", "AuthFilter", drogon::Get);
    ADD_METHOD_TO(RunsController::remove, "/api/v1/runs/{id}", "AuthFilter", drogon::Delete);
    ADD_METHOD_TO(RunsController::baseline, "/api/v1/runs/{id}/baseline", "AuthFilter", drogon::Post);
    ADD_METHOD_TO(RunsController::rerun, "/api/v1/runs/{id}/rerun", "AuthFilter", drogon::Post);
    ADD_METHOD_TO(RunsController::export_run, "/api/v1/runs/{id}/export", "AuthFilter", drogon::Get);
    ADD_METHOD_TO(RunsController::report, "/api/v1/runs/{id}/report", "AuthFilter", drogon::Get);
    METHOD_LIST_END

    void list(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&);
    void create(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&);
    void get(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
    void cancel(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
    void pause(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
    void resume(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
    // GET /api/v1/runs/{id}/results — paginated result listing
    void results(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
    // GET /api/v1/runs/{id}/events — SSE stream of run state/result events
    void events(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
    // DELETE /api/v1/runs/{id}
    void remove(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
    // POST /api/v1/runs/{id}/baseline
    void baseline(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
    // POST /api/v1/runs/{id}/rerun
    void rerun(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
    // GET /api/v1/runs/{id}/export?format=csv|json
    void export_run(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);
    // GET /api/v1/runs/{id}/report?format=html
    void report(const drogon::HttpRequestPtr&, std::function<void(const drogon::HttpResponsePtr&)>&&, std::string id);

  private:
    RunService& svc_;
    ConfigService& cfg_svc_;
};

} // namespace acadia::rest
