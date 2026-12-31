#pragma once
// repositories/OtaRepository.h
#include <optional>
#include <string>
#include <vector>

namespace acadia
{

struct OtaUpgrade
{
    std::string id;
    std::string board_id; // task 97: target board for dispatch
    std::string artifact_path;
    std::string artifact_hash;
    int64_t artifact_size = 0;
    std::string from_version;
    std::string to_version;
    std::string status;
    int progress = 0;
    std::string started_at;
    std::string ended_at;
    std::string error_message;
    std::string rolled_back_from;
    std::string created_at;
    std::string created_by;
};

class OtaRepository
{
  public:
    OtaUpgrade create(const OtaUpgrade& u);
    std::optional<OtaUpgrade> find_by_id(const std::string& id);
    std::vector<OtaUpgrade> list(int limit = 100, int offset = 0);
    void remove(const std::string& id);
    void update_status(const std::string& id, const std::string& status, int progress = -1, const std::string& error = "");
    // BUG-073: conditional status update; returns true if a row was updated.
    bool update_status_if(const std::string& id, const std::string& new_status, const std::string& required_status, int progress = 0);
    void set_ended(const std::string& id, const std::string& status, const std::string& error = "");
    void set_board(const std::string& id, const std::string& board_id);
};

} // namespace acadia
