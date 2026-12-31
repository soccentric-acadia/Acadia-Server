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

void ClientRegistry::Unregister(const std::string& board_id, Stream* only_if_stream)
{
    std::lock_guard<std::mutex> lk(mu_);
    auto it = streams_.find(board_id);
    if (it == streams_.end())
        return;
    // BUG-081: only unregister if the current stream matches (a newer connection
    // with the same board_id may have replaced it).
    if (only_if_stream != nullptr && it->second != only_if_stream)
        return;
    write_mu_.erase(it->second);
    streams_.erase(it);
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
    return WriteSafe(stream, msg);
}

bool ClientRegistry::WriteSafe(Stream* stream, const acadia::stream::ServerMessage& msg)
{
    if (!stream)
        return false;
    std::shared_ptr<std::mutex> mtx;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto& slot = write_mu_[stream];
        if (!slot) slot = std::make_shared<std::mutex>();
        mtx = slot;
    }
    std::lock_guard<std::mutex> wl(*mtx);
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

std::vector<std::string> ClientRegistry::RunsForBoard(const std::string& board_id) const
{
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<std::string> out;
    for (const auto& [rid, bid] : run_owner_)
        if (bid == board_id) out.push_back(rid);
    return out;
}

} // namespace acadia::grpc
