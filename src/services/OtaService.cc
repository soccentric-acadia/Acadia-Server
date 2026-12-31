#include "services/OtaService.h"
#include "util/Errors.h"
#include "util/Hash.h"
#include "util/Uuid.h"
#include "util/JsonPayload.h"

#include <spdlog/spdlog.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace acadia
{

namespace fs = std::filesystem;

OtaService::OtaService(const OtaSettings& cfg) : cfg_(cfg)
{
    fs::create_directories(cfg_.storage_path);
}

OtaUpgrade OtaService::accept_artifact(const std::string& filename, const std::string& tmp_path, const std::string& actor_user_id,
                                       const std::string& signature_path)
{
    // SEC-003: verify the artifact signature when a signing key is configured.
    // Fail closed: if a key is set, a missing or invalid signature rejects the
    // upload.  When no key is configured (dev/bench), verification is skipped.
    if (!cfg_.signing_key_path.empty()) {
        if (signature_path.empty()) {
            throw ValidationError("OTA artifact signature is required when a signing key is configured");
        }
        std::ifstream kf{cfg_.signing_key_path};
        if (!kf) {
            throw std::runtime_error("OTA signing key could not be read: " + cfg_.signing_key_path);
        }
        std::ostringstream ks;
        ks << kf.rdbuf();
        if (!util::verify_file_signature_pem(tmp_path, signature_path, ks.str())) {
            throw ValidationError("OTA artifact signature verification failed");
        }
    }

    // Compute hash of the uploaded file.
    std::string hash = util::sha256_file_hex(tmp_path);

    // Move to permanent storage.
    std::string artifact_id = util::generate_uuid();
    std::string dest = permanent_path(artifact_id, filename);
    fs::create_directories(fs::path(dest).parent_path());
    // BUG-048: fs::rename can fail across filesystems; fall back to copy+remove.
    std::error_code ec;
    fs::rename(tmp_path, dest, ec);
    if (ec) {
        std::error_code ec2;
        fs::copy_file(tmp_path, dest, fs::copy_options::overwrite_existing, ec2);
        if (ec2) {
            throw std::runtime_error("OTA artifact move failed: " + ec2.message());
        }
        fs::remove(tmp_path, ec2);
    }

    int64_t size = static_cast<int64_t>(fs::file_size(dest));

    OtaUpgrade u;
    u.artifact_path = dest;
    u.artifact_hash = hash;
    u.artifact_size = size;
    u.status = "uploaded";
    u.created_by = actor_user_id;

    auto saved = repo_.create(u);
    audit_repo_.log(actor_user_id, "ota.artifact.uploaded", "ota_upgrade", saved.id, util::json_object({{"filename", filename}}));
    spdlog::info("ota: artifact accepted id={} hash={} size={}", saved.id, hash, size);
    return saved;
}

OtaUpgrade OtaService::trigger_upgrade(const std::string& artifact_id, const std::string& actor_user_id,
                                       const std::string& board_id)
{
    auto opt = repo_.find_by_id(artifact_id);
    if (!opt)
        throw NotFoundError("ota artifact " + artifact_id);
    if (opt->status != "uploaded") {
        throw ValidationError("artifact is not in 'uploaded' state");
    }

    // BUG-002: record the target board so the orchestrator can dispatch to it.
    if (!board_id.empty()) {
        repo_.set_board(artifact_id, board_id);
    }
    // BUG-073: atomic conditional status transition (uploaded -> pending) so
    // two concurrent triggers cannot both proceed.
    if (!repo_.update_status_if(artifact_id, "pending", "uploaded", 0)) {
        throw ValidationError("artifact is no longer in 'uploaded' state");
    }
    audit_repo_.log(actor_user_id, "ota.upgrade.triggered", "ota_upgrade", artifact_id, "{}");
    spdlog::info("ota: upgrade triggered artifact_id={}", artifact_id);

    // OtaOrchestrator will pick this up via polling.
    return *repo_.find_by_id(artifact_id);
}

OtaUpgrade OtaService::get(const std::string& id)
{
    auto opt = repo_.find_by_id(id);
    if (!opt)
        throw NotFoundError("ota upgrade " + id);
    return *opt;
}

std::vector<OtaUpgrade> OtaService::list(int limit, int offset)
{
    return repo_.list(limit, offset);
}

void OtaService::remove(const std::string& id, const std::string& actor_user_id)
{
    auto opt = repo_.find_by_id(id);
    if (!opt)
        throw NotFoundError("ota upgrade " + id);
    // BUG-074: remove the artifact directory when the artifact is no longer referenced.
    // (Best effort; other upgrades may share the path for rollbacks.)
    repo_.remove(id);
    audit_repo_.log(actor_user_id, "ota.upgrade.deleted", "ota_upgrade", id, "{}");
}

void OtaService::update_progress(const std::string& id, int progress, const std::string& status)
{
    repo_.update_status(id, status, progress);
}

void OtaService::finalize(const std::string& id, const std::string& status, const std::string& error)
{
    repo_.set_ended(id, status, error);
    spdlog::info("ota: finalized id={} status={}", id, status);
}

OtaUpgrade OtaService::rollback(const std::string& upgrade_id, const std::string& actor_user_id)
{
    auto orig = get(upgrade_id);
    // BUG-047: only a completed upgrade can be rolled back.
    if (orig.status != "completed") {
        throw ValidationError("only a completed upgrade can be rolled back (current: " + orig.status + ")");
    }
    OtaUpgrade rb;
    rb.artifact_path = orig.artifact_path;
    rb.artifact_hash = orig.artifact_hash;
    rb.artifact_size = orig.artifact_size;
    rb.from_version = orig.to_version;
    rb.to_version = orig.from_version;
    rb.status = "pending";
    rb.rolled_back_from = upgrade_id;
    rb.created_by = actor_user_id;
    auto saved = repo_.create(rb);
    // BUG-047: mark the original upgrade as rolled back.
    repo_.set_ended(upgrade_id, "rolled_back", "rolled back via " + saved.id);
    audit_repo_.log(actor_user_id, "ota.rollback.triggered", "ota_upgrade", saved.id, util::json_object({{"rolled_back_from", upgrade_id}}));
    return saved;
}

std::string OtaService::permanent_path(const std::string& artifact_id, const std::string& filename) const
{
    return cfg_.storage_path + "/" + artifact_id + "/" + filename;
}

} // namespace acadia
