#pragma once
// grpc_server/ClientRegistry.h — tracks active client (board) connections and
// dispatches Server→Client control messages (task 85). The ClientService Connect
// handler registers its stream here; Run/Hal orchestration uses SendControl to
// route configure/start/pause/resume/stop/restart to the right board.

#include "client_service.grpc.pb.h"
#include "client_service.pb.h"

#include <grpcpp/grpcpp.h>

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <mutex>
#include <vector>

namespace acadia::grpc
{

class ClientRegistry
{
  public:
    using Stream = ::grpc::ServerReaderWriter<acadia::stream::ServerMessage, acadia::stream::ClientMessage>;

    void Register(const std::string& board_id, Stream* stream);
    void Unregister(const std::string& board_id, Stream* only_if_stream = nullptr);
    bool Has(const std::string& board_id) const;

    // Board ids with a live control stream (RunDispatcher target selection).
    std::vector<std::string> connected() const;

    // Send a control message to a board. Returns true if dispatched (a client
    // for that board was connected and the write succeeded).
    bool SendControl(const std::string& board_id, acadia::stream::ServerMessage msg);

    // BUG-052: serialise all writes to a single stream (gRPC sync Write is not
    // thread-safe).  Callers that have a raw Stream* use this helper.
    bool WriteSafe(Stream* stream, const acadia::stream::ServerMessage& msg);

    // BUG-005: run -> board ownership so a stream cannot inject results into a
    // run it does not own.
    void AssignRun(const std::string& run_id, const std::string& board_id);
    std::string RunOwner(const std::string& run_id) const;
    void ReleaseRun(const std::string& run_id);
    // BUG-115: run ids owned by a board (for cleanup on disconnect).
    std::vector<std::string> RunsForBoard(const std::string& board_id) const;

  private:
    mutable std::mutex mu_;
    std::unordered_map<std::string, Stream*> streams_;
    std::unordered_map<std::string, std::string> run_owner_;
    // Per-stream write mutexes (keyed by Stream* address).
    std::unordered_map<Stream*, std::shared_ptr<std::mutex>> write_mu_;
};

} // namespace acadia::grpc
