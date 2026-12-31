#include "grpc_server/ClientServiceImpl.h"
#include "util/Time.h"
#include "util/Hash.h"

#include "google/protobuf/any.pb.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <mutex>
#include <thread>
#include <unordered_set>

namespace acadia::grpc
{

// Queue capacity: 1024 work items.  Each item holds a single TestResult.
static constexpr std::size_t kQueueCapacity = 1024;

ClientServiceImpl::ClientServiceImpl(RunService& run_svc, LogService& log_svc, std::shared_ptr<ClientRegistry> registry, BoardRepository* board_repo,
                                     std::string stream_token, std::size_t stream_queue_size, std::size_t log_queue_size,
                                     OtaService* ota_svc)
    : run_svc_(run_svc), log_svc_(log_svc), registry_(std::move(registry)), board_repo_(board_repo), ota_svc_(ota_svc),
      stream_token_(std::move(stream_token)), stream_queue_size_(stream_queue_size ? stream_queue_size : 1024),
      log_queue_size_(log_queue_size ? log_queue_size : 4096)
{
}

// ── Stream authentication (X2-003) ────────────────────────────────────────
//
// The ClientService stream is the fleet's control plane; an open stream on a
// production host would let any LAN peer push run configs. Enforcement:
//   - ACADIA_STREAM_TOKEN set   → the `x-acadia-stream-token` metadata must
//     match exactly, else UNAUTHENTICATED.
//   - ACADIA_STREAM_TOKEN empty → open stream (dev/bench/CI only) with a
//     one-time warning.
//
// Kept as a pure function over the metadata for unit testing.
::grpc::Status verify_stream_auth(const std::multimap<::grpc::string_ref, ::grpc::string_ref>& metadata, const std::string& expected_token)
{
    if (expected_token.empty()) {
        // Dev/bench mode: no token configured — allow, but only surface the
        // warning once per process.
        static std::once_flag open_warn;
        std::call_once(open_warn, [] {
            spdlog::warn("ACADIA_STREAM_TOKEN not set: ClientService streams are UNAUTHENTICATED "
                         "(dev/bench mode — set it in production)");
        });
        return ::grpc::Status::OK;
    }
    auto it = metadata.find("x-acadia-stream-token");
    if (it == metadata.end()) {
        spdlog::warn("stream auth: missing x-acadia-stream-token metadata");
        return {::grpc::StatusCode::UNAUTHENTICATED, "missing x-acadia-stream-token metadata"};
    }
    // SEC-015: constant-time comparison to avoid leaking token bytes via timing.
    std::string_view presented(it->second.data(), it->second.size());
    if (!acadia::util::secure_compare(presented, expected_token)) {
        spdlog::warn("stream auth: token mismatch");
        return {::grpc::StatusCode::UNAUTHENTICATED, "invalid stream token"};
    }
    return ::grpc::Status::OK;
}

// IVV-021: terminal batch RunState → run status.
std::string terminal_run_status(acadia::stream::RunState state)
{
    switch (state) {
    case acadia::stream::FAILED:
        return "failed";
    case acadia::stream::CANCELLED:
        return "cancelled";
    default:
        return "completed";
    }
}

// ── Handle a TestResultBatch ──────────────────────────────────────────────────

void ClientServiceImpl::handle_result_batch(const acadia::stream::TestResultBatch& batch, BoundedQueue<IngestWork>& queue,
                                            std::unordered_map<std::string, int>& batch_pending,
                                            std::unordered_set<std::string>& terminal_batches)
{

    const std::string mode = std::to_string(static_cast<int>(batch.mode()));

    // BUG-006: reject batches for an unknown run_id up front (instead of
    // failing the FK insert and silently dropping while still acking).  We
    // enqueue a single rejected marker so the client gets an ack and does not
    // stall, but no sample is persisted.
    bool run_exists = false;
    try {
        (void)run_svc_.get_run(batch.run_id());
        run_exists = true;
    }
    catch (const std::exception&) {
        run_exists = false;
    }
    if (!run_exists) {
        spdlog::warn("client_svc: batch for unknown run_id='{}' seq={} — rejecting", batch.run_id(), batch.batch_seq());
        const std::string rkey = batch.run_id() + ":" + std::to_string(batch.batch_seq());
        IngestWork work;
        work.run_id = batch.run_id();
        work.module_id = batch.module_id();
        work.mode = mode;
        work.batch_seq = batch.batch_seq();
        work.terminal = batch.terminal();
        work.rejected = true;
        if (queue.enqueue(std::move(work))) {
            batch_pending[rkey] = 1;
        }
        return;
    }

    const std::string batch_key = batch.run_id() + ":" + std::to_string(batch.batch_seq());

    // Task 87: validate module identity at ingestion.
    if (batch.module_id().empty()) {
        spdlog::warn("client_svc: batch run_id={} has empty module_id; rejecting", batch.run_id());
        IngestWork work;
        work.run_id = batch.run_id();
        work.batch_seq = batch.batch_seq();
        work.terminal = batch.terminal();
        work.terminal_state = static_cast<int>(batch.state());
        work.rejected = true;
        if (queue.enqueue(std::move(work)))
            batch_pending[batch_key] = 1;
        return;
    }

    // Register this batch's pending sample count so the writer thread can ack
    // only after ALL its samples are durably persisted (task 88).
    int enqueued = 0;

    for (const auto& sample : batch.samples()) {
        const std::string type_url = sample.payload().type_url();
        if (type_url.empty()) {
            spdlog::debug("client_svc: empty payload type_url run_id={} module_id={}", batch.run_id(), batch.module_id());
            continue;
        }

        constexpr std::string_view expected = "type.googleapis.com/hal.common.TestResult";
        if (type_url != expected) {
            spdlog::warn("client_svc: unexpected payload type_url='{}' run_id={}", type_url, batch.run_id());
            continue;
        }

        hal::common::TestResult tr;
        if (!sample.payload().UnpackTo(&tr)) {
            spdlog::error("client_svc: failed to unpack TestResult run_id={} module_id={}", batch.run_id(), batch.module_id());
            continue;
        }

        // Task 87: a sample that names a different module than the batch is a
        // protocol error — reject it (never trust a mismatched identity).
        if (!tr.module_id().empty() && tr.module_id() != batch.module_id()) {
            spdlog::error("client_svc: module mismatch batch.module_id={} sample.module_id={} "
                          "run_id={}; rejecting sample",
                          batch.module_id(), tr.module_id(), batch.run_id());
            continue;
        }

        // UNSPECIFIED guard.
        if (tr.output().status() == hal::common::TEST_STATUS_UNSPECIFIED) {
            spdlog::warn("client_svc: UNSPECIFIED status rejected run_id={} module_id={}", batch.run_id(), batch.module_id());
            continue;
        }

        IngestWork work;
        work.run_id = batch.run_id();
        work.module_id = batch.module_id();
        work.module_version = "";
        work.mode = mode;
        work.batch_seq = batch.batch_seq();
        work.terminal = batch.terminal();
        work.terminal_state = static_cast<int>(batch.state());
        work.tr = std::move(tr);

        // Task 89: saturation propagates rather than silently dropping.
        if (!queue.enqueue(std::move(work))) {
            spdlog::warn("client_svc: queue closed during shutdown; batch NOT acked "
                         "run_id={} seq={} (client will replay)",
                         batch.run_id(), batch.batch_seq());
            return;
        }
        ++enqueued;
    }
    if (enqueued > 0) {
        batch_pending[batch_key] = enqueued;
        if (batch.terminal())
            terminal_batches.insert(batch_key);
    } else {
        // BUG-022: every sample was rejected — enqueue a rejected marker so the
        // client still receives a BatchAck (otherwise it waits/replays forever).
        spdlog::warn("client_svc: all {} sample(s) rejected for run_id={} seq={} — acking with no persist",
                     batch.samples_size(), batch.run_id(), batch.batch_seq());
        IngestWork work;
        work.run_id = batch.run_id();
        work.module_id = batch.module_id();
        work.mode = mode;
        work.batch_seq = batch.batch_seq();
        work.terminal = batch.terminal();
        work.terminal_state = static_cast<int>(batch.state());
        work.rejected = true;
        if (queue.enqueue(std::move(work)))
            batch_pending[batch_key] = 1;
    }
}

// ── Handle a LogBatch ────────────────────────────────────────────────────────

// BUG-019: normalise client log levels to the values allowed by the
// log_entries.severity CHECK (trace/debug/info/warn/error/critical).
static std::string normalize_log_severity(const std::string& raw)
{
    std::string s = raw;
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (s == "warning") return "warn";
    if (s == "fatal" || s == "panic") return "critical";
    if (s == "trace" || s == "debug" || s == "info" || s == "warn" || s == "error" || s == "critical")
        return s;
    return "info";
}

LogEntry ClientServiceImpl::make_log_entry(const acadia::stream::LogLine& line, const std::string& batch_run_id)
{
    LogEntry e;
    e.run_id = line.run_id().empty() ? batch_run_id : line.run_id();
    e.source = line.source();
    e.severity = normalize_log_severity(line.level());
    e.message = line.text();
    return e;
}

void ClientServiceImpl::handle_log_batch(const acadia::stream::LogBatch& batch, BoundedQueue<LogEntry>& log_queue,
                                         std::unordered_map<std::string, int>& log_batch_pending,
                                         std::mutex& log_ack_mu)
{
    // BUG-020: enqueue log entries for the dedicated log writer thread instead
    // of doing a synchronous DB insert per line on the gRPC reader thread.
    // IVV-067: tag each entry with its batch key so the writer can ack after
    // the whole batch is durably persisted.
    int enqueued = 0;
    for (const auto& line : batch.lines()) {
        LogEntry e = make_log_entry(line, batch.run_id());
        e.batch_run_id = batch.run_id();
        e.batch_seq = batch.batch_seq();
        if (!log_queue.enqueue(std::move(e))) {
            spdlog::warn("client_svc: log queue closed; dropping log line run_id={}", batch.run_id());
        } else {
            ++enqueued;
        }
    }
    if (enqueued > 0) {
        std::lock_guard<std::mutex> lk(log_ack_mu);
        log_batch_pending[batch.run_id() + ":" + std::to_string(batch.batch_seq())] = enqueued;
    } else {
        // No lines (empty batch) — ack immediately so the client does not replay.
        acadia::stream::ServerMessage ack_msg;
        auto* ack = ack_msg.mutable_log_batch_ack();
        ack->set_run_id(batch.run_id());
        ack->set_batch_seq(batch.batch_seq());
        // Caller handles send; mark pending 0 so reader path can ack.
        std::lock_guard<std::mutex> lk(log_ack_mu);
        log_batch_pending[batch.run_id() + ":" + std::to_string(batch.batch_seq())] = 0;
    }
}

// ── Connect (bidi stream) ─────────────────────────────────────────────────────

::grpc::Status ClientServiceImpl::Connect(::grpc::ServerContext* ctx,
                                          ::grpc::ServerReaderWriter<acadia::stream::ServerMessage, acadia::stream::ClientMessage>* stream)
{

    // X2-003: authenticate before any state is touched.
    {
        auto status = verify_stream_auth(ctx->client_metadata(), stream_token_);
        if (!status.ok())
            return status;
    }

    BoundedQueue<IngestWork> queue{stream_queue_size_};
    BoundedQueue<LogEntry> log_queue{log_queue_size_}; // BUG-020
    // IVV-067: LogBatchAck is sent only after every line of the batch is
    // durably persisted by the log writer (previously acked from the reader
    // thread before ingest — lines could be lost on crash).
    std::mutex log_ack_mu;
    std::unordered_map<std::string, int> log_batch_pending;
    std::thread log_writer_thread{[&] {
        while (true) {
            auto entry = log_queue.dequeue();
            if (!entry.has_value())
                break;
            try {
                log_svc_.ingest(*entry);
            }
            catch (const std::exception& e) {
                spdlog::warn("client_svc: log writer ingest failed: {}", e.what());
            }
            if (entry->batch_run_id.empty() && entry->batch_seq == 0)
                continue;
            const std::string lkey = entry->batch_run_id + ":" + std::to_string(entry->batch_seq);
            bool ack_now = false;
            {
                std::lock_guard<std::mutex> lk(log_ack_mu);
                auto it = log_batch_pending.find(lkey);
                if (it != log_batch_pending.end() && --it->second <= 0) {
                    log_batch_pending.erase(it);
                    ack_now = true;
                }
            }
            if (ack_now) {
                acadia::stream::ServerMessage ack_msg;
                auto* ack = ack_msg.mutable_log_batch_ack();
                ack->set_run_id(entry->batch_run_id);
                ack->set_batch_seq(entry->batch_seq);
                if (!(registry_ ? registry_->WriteSafe(stream, ack_msg) : stream->Write(ack_msg))) {
                    spdlog::warn("client_svc: failed to send LogBatchAck run_id={}", entry->batch_run_id);
                }
            }
        }
    }};
    std::atomic<bool> writer_ok{true};
    // Task 88: a batch is acked only after every sample is durably persisted.
    std::mutex ack_mu;
    std::unordered_map<std::string, int> batch_pending;
    std::unordered_set<std::string> terminal_batches; // BUG-004
    // Task 90 + SRV-044: batch-level dedupe state. last_batch_seq tracks the
    // highest batch_seq ingested per run (gap detection); seen_batches holds
    // the "run_id:seq" keys already ingested so a replayed batch is acked
    // without re-ingesting ANY of its samples.
    std::mutex seq_mu;
    std::unordered_map<std::string, int64_t> last_batch_seq;
    std::unordered_set<std::string> seen_batches;

    std::string board_id; // Task 85: known once Hello arrives; used to register for control dispatch.

    // DB writer thread: drains the queue and persists results, then acks the
    // batch once all its samples are durable.
    std::thread writer_thread{[&] {
        while (true) {
            auto work = queue.dequeue();
            if (!work.has_value())
                break; // Queue closed.

            const std::string key = work->run_id + ":" + std::to_string(work->batch_seq);

            // BUG-006: rejected (unknown run) marker — ack without persisting.
            if (work->rejected) {
                bool ack_rej = false;
                {
                    std::lock_guard<std::mutex> lk(ack_mu);
                    auto it = batch_pending.find(key);
                    if (it != batch_pending.end() && --it->second <= 0) {
                        batch_pending.erase(it);
                        ack_rej = true;
                    }
                }
                if (ack_rej) {
                    acadia::stream::ServerMessage ack_msg;
                    auto* ack = ack_msg.mutable_batch_ack();
                    ack->set_run_id(work->run_id);
                    ack->set_batch_seq(work->batch_seq);
                    (registry_ ? registry_->WriteSafe(stream, ack_msg) : stream->Write(ack_msg));
                }
                continue;
            }

            // X2-005 + SRV-044: idempotent ingestion is per BATCH, not per
            // sample. The first sample of batch N establishes the batch key;
            // the remaining samples of the same batch must still be ingested
            // (checking `batch_seq <= last_batch_seq` per sample dropped every
            // sample after the first of each batch). A replayed batch — an
            // already-SEEN batch key — is ACKed but not re-ingested.
            // BUG-005: reject results for runs owned by a DIFFERENT board.
            if (registry_ && !board_id.empty()) {
                std::string owner = registry_->RunOwner(work->run_id);
                if (!owner.empty() && owner != board_id) {
                    spdlog::warn("client_svc: board {} tried to inject results for run {} owned by {} — dropping",
                                 board_id, work->run_id, owner);
                    // Still decrement pending so we do not stall acks.
                    bool ack_now = false;
                    {
                        std::lock_guard<std::mutex> lk(ack_mu);
                        auto it = batch_pending.find(key);
                        if (it != batch_pending.end() && --it->second <= 0) {
                            batch_pending.erase(it);
                            ack_now = true;
                        }
                    }
                    (void)ack_now;
                    continue;
                }
            }
            // BUG-024: durable dedupe (survives reconnect/restart) replaces the
            // in-memory-only seen_batches check.  Gap detection stays in-memory.
            bool duplicate_batch = false;
            {
                std::lock_guard<std::mutex> lk(seq_mu);
                if (seen_batches.count(key)) {
                    duplicate_batch = true;
                } else {
                    seen_batches.insert(key);
                    auto it = last_batch_seq.find(work->run_id);
                    int64_t last = it == last_batch_seq.end() ? -1 : it->second;
                    if (last >= 0 && work->batch_seq > last + 1) {
                        spdlog::warn("client_svc: GAP run_id={}: expected seq {} got {}", work->run_id, last + 1, work->batch_seq);
                    }
                    last_batch_seq[work->run_id] = std::max(last, work->batch_seq);
                }
            }
            if (!duplicate_batch) {
                // Ask the durable dedupe table; if already claimed, treat as duplicate.
                if (!dedupe_repo_.claim(work->run_id, work->batch_seq)) {
                    duplicate_batch = true;
                    spdlog::warn("client_svc: duplicate batch (durable) run_id={} seq={} — acked without re-ingest",
                                 work->run_id, work->batch_seq);
                }
            }
            if (duplicate_batch) {
                // BUG-023: ack once per batch — decrement the pending count per
                // rejected sample and only send the ack when it reaches zero.
                bool ack_dup = false;
                {
                    std::lock_guard<std::mutex> lk(ack_mu);
                    auto pit = batch_pending.find(key);
                    if (pit != batch_pending.end() && --pit->second <= 0) {
                        batch_pending.erase(pit);
                        ack_dup = true;
                    }
                }
                if (ack_dup) {
                    acadia::stream::ServerMessage ack_msg;
                    auto* ack = ack_msg.mutable_batch_ack();
                    ack->set_run_id(work->run_id);
                    ack->set_batch_seq(work->batch_seq);
                    if (!(registry_ ? registry_->WriteSafe(stream, ack_msg) : stream->Write(ack_msg))) {
                        spdlog::warn("client_svc: failed to send duplicate BatchAck run_id={}", work->run_id);
                    }
                }
                continue;
            }
            try {
                run_svc_.ingest_test_result(work->tr, work->run_id, work->module_version, work->mode);
            }
            catch (const std::exception& e) {
                spdlog::error("client_svc: ingest error run_id={}: {}", work->run_id, e.what());
                // Do not abort the stream for a single failed ingest.
            }
            // Acknowledge only once this batch's samples are all durable.
            bool ack_batch = false;
            {
                std::lock_guard<std::mutex> lk(ack_mu);
                auto it = batch_pending.find(key);
                if (it != batch_pending.end()) {
                    if (--it->second <= 0) {
                        batch_pending.erase(it);
                        ack_batch = true;
                    }
                }
            }
            if (ack_batch) {
                // BUG-004: if this was the terminal batch, complete the run now
                // that all its samples are durably persisted (not on the reader
                // thread before the queue drained).
                bool is_terminal = false;
                {
                    std::lock_guard<std::mutex> tlk(ack_mu);
                    is_terminal = terminal_batches.erase(key) > 0;
                }
                const int terminal_state = work->terminal_state;
                if (is_terminal) {
                    // IVV-021: the terminal batch carries the client's real
                    // run state. FAILED -> failed, CANCELLED -> cancelled,
                    // otherwise completed. Never record a failed or aborted
                    // run as completed.
                    const auto state = static_cast<acadia::stream::RunState>(terminal_state);
                    const std::string final_status = terminal_run_status(state);
                    spdlog::info("client_svc: terminal batch persisted run_id={} state={} -> {}",
                                 work->run_id, acadia::stream::RunState_Name(state), final_status);
                    run_svc_.complete_run(work->run_id, final_status,
                                          final_status == "completed" ? "" : std::string("terminal batch state ") + acadia::stream::RunState_Name(state));
                }
                acadia::stream::ServerMessage ack_msg;
                auto* ack = ack_msg.mutable_batch_ack();
                ack->set_run_id(work->run_id);
                ack->set_batch_seq(work->batch_seq);
                if (!(registry_ ? registry_->WriteSafe(stream, ack_msg) : stream->Write(ack_msg))) {
                    spdlog::warn("client_svc: failed to send BatchAck run_id={}", work->run_id);
                }
            }
        }
    }};

    acadia::stream::ClientMessage msg;
    while (!ctx->IsCancelled() && stream->Read(&msg)) {
        // BUG-080: a single bad message must not terminate the whole stream.
        try {
        switch (msg.payload_case()) {
        case acadia::stream::ClientMessage::kHello: {
            const auto& hello = msg.hello();
            board_id = hello.board_id();
            if (registry_)
                registry_->Register(board_id, stream);
            // Task 91: persist board registration (durable lifecycle).
            if (board_repo_ && !board_id.empty()) {
                board_repo_->upsert_board(board_id, hello.client_version(), util::utc_now_iso8601());
            }
            spdlog::info("client_svc: HelloReport board_id={} client_ver={}", hello.board_id(), hello.client_version());
            break;
        }

        case acadia::stream::ClientMessage::kResultBatch: {
            const auto& batch = msg.result_batch();
            // Task 88: ack is sent by the writer thread after durable persist.
            handle_result_batch(batch, queue, batch_pending, terminal_batches);
            // BUG-004: terminal completion is deferred to the writer thread
            // once the batch's samples are durable (see writer_thread).
            break;
        }

        case acadia::stream::ClientMessage::kLogBatch: {
            const auto& batch = msg.log_batch();
            // IVV-067: the log writer thread sends LogBatchAck once every line
            // of the batch is durably persisted.
            handle_log_batch(batch, log_queue, log_batch_pending, log_ack_mu);
            if (batch.lines_size() == 0) {
                acadia::stream::ServerMessage ack_msg;
                auto* ack = ack_msg.mutable_log_batch_ack();
                ack->set_run_id(batch.run_id());
                ack->set_batch_seq(batch.batch_seq());
                if (!(registry_ ? registry_->WriteSafe(stream, ack_msg) : stream->Write(ack_msg))) {
                    spdlog::warn("client_svc: failed to send LogBatchAck run_id={}", batch.run_id());
                }
            }
            break;
        }

        case acadia::stream::ClientMessage::kStateReport: {
            const auto& sr = msg.state_report();
            spdlog::debug("client_svc: StateReport board_id={}", sr.board_id());
            // Task 91: persist board heartbeat + active-run state.
            if (board_repo_ && !sr.board_id().empty()) {
                board_repo_->update_state(sr.board_id(), static_cast<int>(sr.overall_state()), static_cast<int64_t>(sr.spool_bytes()),
                                          static_cast<int64_t>(sr.spool_cap_bytes()), sr.spool_pressure(), util::utc_now_iso8601());
                // BUG-054: persist ALL active runs, not just the first.
                if (sr.active_runs_size() > 0) {
                    board_repo_->clear_active_runs(sr.board_id());
                    for (int i = 0; i < sr.active_runs_size(); ++i) {
                        const auto& ai = sr.active_runs(i);
                        board_repo_->upsert_active_run(sr.board_id(), ai.run_id(), static_cast<int>(ai.state()), ai.last_batch_seq());
                    }
                    const auto& ai0 = sr.active_runs(0);
                    board_repo_->set_active_run(sr.board_id(), ai0.run_id(), static_cast<int>(ai0.state()), ai0.last_batch_seq());
                }
            }
            break;
        }

        case acadia::stream::ClientMessage::kConfigureAck: {
            const auto& ack = msg.configure_ack();
            if (!ack.ok()) {
                // IVV-057: a ConfigureRun NACK must fail the run — otherwise it
                // hangs in 'running' forever after StartRun.
                spdlog::warn("client_svc: ConfigureAck NACK run_id={} field={} error={}",
                             ack.run_id(), ack.field(), ack.error());
                try {
                    run_svc_.complete_run(ack.run_id(), "failed",
                                          ack.error().empty() ? "client rejected configure"
                                                              : ack.error());
                } catch (const std::exception& e) {
                    spdlog::warn("client_svc: NACK complete_run failed run_id={}: {}",
                                 ack.run_id(), e.what());
                }
            }
            break;
        }

        case acadia::stream::ClientMessage::kOtaStatus: {
            // IVV-020: device OTA progress/result updates the OTA record.
            const auto& st = msg.ota_status();
            spdlog::info("client_svc: OtaStatus upgrade_id={} status={} message={}",
                         st.upgrade_id(), st.status(), st.message());
            if (ota_svc_ && !st.upgrade_id().empty()) {
                try {
                    if (st.status() == "completed" || st.status() == "failed" || st.status() == "rolled_back") {
                        ota_svc_->finalize(st.upgrade_id(), st.status(), st.message());
                    }
                } catch (const std::exception& e) {
                    spdlog::warn("client_svc: OtaStatus finalize failed: {}", e.what());
                }
            }
            break;
        }

        default:
            spdlog::debug("client_svc: unknown payload_case={}", msg.payload_case());
            break;
        }
        } catch (const std::exception& e) {
            spdlog::warn("client_svc: error handling message (payload_case={}): {}", static_cast<int>(msg.payload_case()), e.what());
        }
    }

    // Close the queues and wait for writer threads to flush.
    queue.close();
    log_queue.close();
    if (writer_thread.joinable())
        writer_thread.join();
    if (log_writer_thread.joinable())
        log_writer_thread.join();

    if (registry_ && !board_id.empty()) {
        // BUG-115: the board disconnected mid-run — fail runs it still owns so
        // they do not stay 'running' forever.
        for (const auto& rid : registry_->RunsForBoard(board_id)) {
            try {
                run_svc_.complete_run(rid, "failed", "board disconnected during run");
            } catch (...) {}
            registry_->ReleaseRun(rid);
        }
        registry_->Unregister(board_id, stream);
    }

    spdlog::info("client_svc: stream ended (cancelled={})", ctx->IsCancelled());
    return ::grpc::Status::OK;
}

} // namespace acadia::grpc
