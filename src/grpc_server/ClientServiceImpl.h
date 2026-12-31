#pragma once
// grpc_server/ClientServiceImpl.h — implements the acadia::stream::ClientService bidi stream.
//
// The Client (on-target device) sends ClientMessage frames over a single persistent stream.
// This implementation:
//   - Processes TestResultBatch frames → extracts ResultSamples → unpacks each Any payload
//     as hal::common::TestResult and calls RunService::ingest_test_result.
//   - Processes LogBatch frames → forwards to LogService.
//   - Processes HelloReport → registers the board.
//   - Sends BatchAck / LogBatchAck responses.
//   - Applies BoundedQueue backpressure: the DB write happens on a dedicated writer thread;
//     the reader thread enqueues work items and blocks only when the queue is full.

#include "grpc_server/ClientRegistry.h"
#include "grpc_server/StreamBackpressure.h"
#include "repositories/BoardRepository.h"
#include "repositories/BatchDedupeRepository.h"
#include "services/LogService.h"
#include "services/OtaService.h"
#include "services/RunService.h"

#include "client_service.grpc.pb.h"
#include "client_service.pb.h"
#include "common.pb.h"

#include <grpcpp/grpcpp.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <thread>

namespace acadia::grpc
{

class ClientServiceImpl final : public acadia::stream::ClientService::Service
{
  public:
    ClientServiceImpl(RunService& run_svc, LogService& log_svc, std::shared_ptr<ClientRegistry> registry, BoardRepository* board_repo,
                      std::string stream_token = {}, std::size_t stream_queue_size = 1024, std::size_t log_queue_size = 4096,
                      OtaService* ota_svc = nullptr);

    ::grpc::Status Connect(::grpc::ServerContext* ctx,
                           ::grpc::ServerReaderWriter<acadia::stream::ServerMessage, acadia::stream::ClientMessage>* stream) override;

  private:
    struct IngestWork
    {
        std::string run_id;
        std::string module_id;
        std::string module_version;
        std::string mode;
        int64_t batch_seq = 0; // Task 88: ack after this batch's samples persist
        bool terminal = false; // BUG-004: complete run only after this batch persists
        int terminal_state = 0; // IVV-021: RunState carried by the terminal batch
        bool rejected = false; // BUG-006: unknown run — ack without persisting
        hal::common::TestResult tr;
    };

    RunService& run_svc_;
    LogService& log_svc_;
    std::shared_ptr<ClientRegistry> registry_; // Task 85: control dispatch
    BoardRepository* board_repo_ = nullptr;
    OtaService* ota_svc_ = nullptr; // IVV-020: OtaStatus frames update OTA state
    BatchDedupeRepository dedupe_repo_; // BUG-024: durable batch dedupe
    std::string stream_token_; // X2-003: required stream metadata token
    std::size_t stream_queue_size_ = 1024; // BUG-021
    std::size_t log_queue_size_ = 4096;    // BUG-021
    // Task 91: board lifecycle persistence

    // Process a single TestResultBatch, enqueue each sample for DB write.
    // Tracks per-batch pending counts so the writer acks only after durable
    // persist (tasks 87/88/89).
    void handle_result_batch(const acadia::stream::TestResultBatch& batch, BoundedQueue<IngestWork>& queue,
                             std::unordered_map<std::string, int>& batch_pending,
                             std::unordered_set<std::string>& terminal_batches);

    // Process a single LogBatch: normalise + enqueue into the log queue
    // (BUG-020: no per-line synchronous DB insert on the reader thread).
    void handle_log_batch(const acadia::stream::LogBatch& batch, BoundedQueue<LogEntry>& log_queue,
                          std::unordered_map<std::string, int>& log_batch_pending,
                          std::mutex& log_ack_mu);
    // Normalised log entry from a wire LogLine (used by handle_log_batch).
    static LogEntry make_log_entry(const acadia::stream::LogLine& line, const std::string& batch_run_id);
};

// X2-003: pure-function stream auth, exposed at namespace scope for unit
// tests. Defined in ClientServiceImpl.cc.
::grpc::Status verify_stream_auth(const std::multimap<::grpc::string_ref, ::grpc::string_ref>& metadata, const std::string& expected_token);

// IVV-021: map a terminal batch's RunState to the persisted run status
// ("completed" | "failed" | "cancelled"). Exposed for unit testing.
std::string terminal_run_status(acadia::stream::RunState state);

} // namespace acadia::grpc
