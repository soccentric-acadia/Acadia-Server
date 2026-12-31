#pragma once
// services/OtaService.h
#include "config/Settings.h"
#include "repositories/AuditRepository.h"
#include "repositories/OtaRepository.h"
#include <string>
#include <vector>

namespace acadia
{

class OtaService
{
  public:
    explicit OtaService(const OtaSettings& cfg);

    // Accept an uploaded artifact. Returns artifact id.
    // SEC-003: signature_path is the detached signature over the artifact's
    // SHA-256 digest; required when a signing key is configured.
    OtaUpgrade accept_artifact(const std::string& filename, const std::string& tmp_path, const std::string& actor_user_id,
                               const std::string& signature_path = "");

    // Trigger an upgrade to the board.
    OtaUpgrade trigger_upgrade(const std::string& artifact_id, const std::string& actor_user_id,
                               const std::string& board_id = "");

    OtaUpgrade get(const std::string& id);
    std::vector<OtaUpgrade> list(int limit = 100, int offset = 0);
    // BUG-074: delete an upgrade and its artifact from disk.
    void remove(const std::string& id, const std::string& actor_user_id);

    // Update progress (called by OtaOrchestrator).
    void update_progress(const std::string& id, int progress, const std::string& status);

    // Finalize.
    void finalize(const std::string& id, const std::string& status, const std::string& error = "");

    // Rollback: creates a new OtaUpgrade with rolled_back_from set.
    OtaUpgrade rollback(const std::string& upgrade_id, const std::string& actor_user_id);

  private:
    OtaSettings cfg_;
    OtaRepository repo_;
    AuditRepository audit_repo_;

    std::string permanent_path(const std::string& artifact_id, const std::string& filename) const;
};

} // namespace acadia
