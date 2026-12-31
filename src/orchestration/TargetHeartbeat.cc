#include "orchestration/TargetHeartbeat.h"
#include "util/Errors.h"
#include "repositories/BoardRepository.h"
#include "util/Time.h"
#include <spdlog/spdlog.h>

namespace acadia::orchestration
{

TargetHeartbeat::TargetHeartbeat(TargetService& target_svc, std::chrono::seconds interval) : target_svc_(target_svc), interval_(interval)
{
}

TargetHeartbeat::~TargetHeartbeat()
{
    stop();
}

void TargetHeartbeat::start()
{
    running_ = true;
    thread_ = std::thread([this] { loop(); });
}

void TargetHeartbeat::stop()
{
    running_ = false;
    if (thread_.joinable())
        thread_.join();
}

void TargetHeartbeat::loop()
{
    while (running_) {
        std::this_thread::sleep_for(interval_);
        try {
            // BUG-039: do not unconditionally mark online.  Consider a board
            // online only if the durable boards table shows a StateReport /
            // Hello within the last 60 seconds.
            BoardRepository boards;
            bool any_recent = false;
            const auto now = std::chrono::system_clock::now();
            for (const auto& rec : boards.list()) {
                if (rec.last_seen_at.empty())
                    continue;
                try {
                    auto parsed = util::parse_iso8601(rec.last_seen_at);
                    auto age = std::chrono::duration_cast<std::chrono::seconds>(now - parsed).count();
                    if (age >= 0 && age <= 60) {
                        any_recent = true;
                        break;
                    }
                }
                catch (...) {
                }
            }
            auto board = target_svc_.get_board();
            if (board) {
                target_svc_.heartbeat(board->id, any_recent ? "online" : "offline");
            }
        }
        catch (const NotFoundError&) {
            // No board registered yet — silently ignore.
        }
        catch (const std::exception& e) {
            spdlog::warn("TargetHeartbeat error: {}", e.what());
        }
    }
}

} // namespace acadia::orchestration
