#pragma once
// grpc_server/HalServiceImpl.h — implements the HalService gRPC service.
// Uses the gRPC sync API for unary RPCs and the async API for streaming RPCs.

// Forward-declare generated types to avoid include-order issues.
// The actual proto headers are included in HalServiceImpl.cc.

#include "config/Settings.h"
#include "registry/ModuleRegistry.h"
#include "grpc_server/ClientRegistry.h"
#include "services/LogService.h"
#include "services/ModuleService.h"
#include "services/RunService.h"

// Include generated gRPC header — path resolved after protoc generation.
#include "hal_service.grpc.pb.h"

#include <grpcpp/grpcpp.h>

#include <memory>
#include <string>

namespace acadia::grpc
{

class HalServiceImpl final : public hal::HalService::Service
{
  public:
    HalServiceImpl(RunService& run_svc, LogService& log_svc, ModuleService& mod_svc, const Settings& settings,
                   std::shared_ptr<acadia::grpc::ClientRegistry> registry = nullptr);

    // Unary RPC — run a single-shot test for one module.
    ::grpc::Status RunSingleShot(::grpc::ServerContext* ctx, const hal::SingleShotRequest* req, hal::common::ResultEnvelope* resp) override;

    // Server-streaming RPCs.
    ::grpc::Status StartLongTerm(::grpc::ServerContext* ctx, const hal::LongTermRequest* req,
                                 ::grpc::ServerWriter<hal::common::ResultEnvelope>* writer) override;

    ::grpc::Status StartMonitoring(::grpc::ServerContext* ctx, const hal::MonitoringRequest* req,
                                   ::grpc::ServerWriter<hal::common::ResultEnvelope>* writer) override;

    ::grpc::Status StartEventBased(::grpc::ServerContext* ctx, const hal::EventBasedRequest* req,
                                   ::grpc::ServerWriter<hal::common::ResultEnvelope>* writer) override;

    // Stop an active run/stream.
    ::grpc::Status Pause(::grpc::ServerContext* ctx, const hal::PauseRequest* req, hal::PauseResponse* resp) override;

    ::grpc::Status Resume(::grpc::ServerContext* ctx, const hal::ResumeRequest* req, hal::ResumeResponse* resp) override;

    ::grpc::Status Stop(::grpc::ServerContext* ctx, const hal::StopRequest* req, hal::StopResponse* resp) override;

    // List available modules.
    ::grpc::Status ListModules(::grpc::ServerContext* ctx, const hal::ListModulesRequest* req, hal::ListModulesResponse* resp) override;

  private:
    // Task 84 + IVV-023: stream results for a run over duration/forever,
    // honoring cancellation/deadline. Takes the full snapshot JSON (module,
    // test selection, common config, monitoring/event condition) so the
    // RunDispatcher dispatches a real ConfigureRun to the board.
    void run_streaming(::grpc::ServerContext* ctx, const std::string& module_id, const std::string& run_mode, hal::common::ExecutionMode exec_mode,
                       const hal::common::CommonConfig& common, ::grpc::ServerWriter<hal::common::ResultEnvelope>* writer,
                       const std::string& snapshot_json);

    // Validate module_id against registry.  Returns non-OK status if invalid.
    ::grpc::Status validate_module(const std::string& module_id);

    // Persist a ResultEnvelope and broadcast to REST subscribers.
    void persist_result(const std::string& run_id, const hal::common::ResultEnvelope& env);

    // Streaming helper: read envelopes from the writer-side and ingest them.
    ::grpc::Status run_streaming(::grpc::ServerContext* ctx, const std::string& run_id, const std::string& module_id,
                                 ::grpc::ServerWriter<hal::common::ResultEnvelope>* writer);

    RunService& run_svc_;
    LogService& log_svc_;
    ModuleService& mod_svc_;
    const Settings& settings_;
    std::shared_ptr<acadia::grpc::ClientRegistry> registry_;
    bool has_connected_board() const;

    // Active runs: run_id → cancellation flag (unique_ptr prevents leak)
    std::mutex cancel_mutex_;
    std::unordered_map<std::string, std::unique_ptr<std::atomic<bool>>> cancel_flags_;

    // IVV-024: session_id → run_id map for Stop/Pause/Resume. The session id
    // is the run id reported in the x-acadia-session-id initial metadata.
    std::mutex session_mutex_;
    std::unordered_map<std::string, std::string> session_runs_;

    // Resolve a Stop/Pause/Resume request to a run_id (session_id, else the
    // latest active run for module_id).
    std::string resolve_run_id(const std::string& module_id, const std::string& session_id);
};

} // namespace acadia::grpc
