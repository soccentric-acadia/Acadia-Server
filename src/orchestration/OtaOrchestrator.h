#pragma once
// orchestration/OtaOrchestrator.h — polls for pending OTA upgrades and drives them.
#include "grpc_server/ClientRegistry.h"
#include "services/OtaService.h"
#include <atomic>
#include <string>
#include <unordered_set>
#include <mutex>
#include <vector>
#include <thread>

namespace acadia::orchestration
{

class OtaOrchestrator
{
  public:
    OtaOrchestrator(OtaService& ota_svc, std::shared_ptr<acadia::grpc::ClientRegistry> registry,
                    std::string public_url = "http://localhost:8080");
    ~OtaOrchestrator();

    void start();
    void stop();

  private:
    void loop();
    void process(const OtaUpgrade& u);

    OtaService& ota_svc_;
    std::shared_ptr<acadia::grpc::ClientRegistry> registry_; // Task 97: real dispatch to board
    std::string public_url_; // IVV-020: base URL the device fetches the artifact from
    std::atomic<bool> running_{false};
    std::thread thread_;
    // BUG-049: track in-flight upgrade ids so a pending upgrade is not
    // re-processed on every poll, and run each upgrade without blocking the loop.
    std::mutex inflight_mu_;
    std::unordered_set<std::string> inflight_;
    std::vector<std::thread> workers_;
};

} // namespace acadia::orchestration
