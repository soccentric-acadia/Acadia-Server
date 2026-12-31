#include "grpc_server/ClientRegistry.h"

#include <spdlog/spdlog.h>

namespace acadia::grpc
{

void ClientRegistry::Register(const std::string& board_id, Stream* stream)
{
    std::lock_guard<std::mutex> lk(mu_);
    streams_[board_id] = stream;
    spdlog::info("client_registry: registered board_id={}", board_id);
}

void ClientRegistry::Unregister(const std::string& board_id)
{
    std::lock_guard<std::mutex> lk(mu_);
    streams_.erase(board_id);
}

bool ClientRegistry::Has(const std::string& board_id) const
{
    std::lock_guard<std::mutex> lk(mu_);
    return streams_.find(board_id) != streams_.end();
}

std::vector<std::string> ClientRegistry::connected() const
{
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<std::string> out;
    out.reserve(streams_.size());
    for (const auto& [id, stream] : streams_) (void)stream, out.push_back(id);
    return out;
}

bool ClientRegistry::SendControl(const std::string& board_id, acadia::stream::ServerMessage msg)
{
    // BUG-053: do not hold the global registry lock while performing the
    // blocking gRPC Write; copy the stream pointer under the lock first.
    Stream* stream = nullptr;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = streams_.find(board_id);
        if (it == streams_.end()) {
            spdlog::warn("client_registry: no connected client for board_id={}", board_id);
            return false;
        }
        stream = it->second;
    }
    return stream->Write(msg);
}

void ClientRegistry::AssignRun(const std::string& run_id, const std::string& board_id)
{
    std::lock_guard<std::mutex> lk(mu_);
    run_owner_[run_id] = board_id;
}

std::string ClientRegistry::RunOwner(const std::string& run_id) const
{
    std::lock_guard<std::mutex> lk(mu_);
    auto it = run_owner_.find(run_id);
    return it == run_owner_.end() ? std::string{} : it->second;
}

void ClientRegistry::ReleaseRun(const std::string& run_id)
{
    std::lock_guard<std::mutex> lk(mu_);
    run_owner_.erase(run_id);
}

} // namespace acadia::grpc
