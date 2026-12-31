#pragma once
// repositories/NotificationRepository.h
#include <optional>
#include <string>
#include <vector>

namespace acadia
{

struct Notification
{
    std::string id;
    std::string kind;
    std::string payload_json;
    std::string read_at; // empty if unread
    std::string created_at;
    std::string user_id; // BUG-036: empty = system/broadcast
};

struct NotificationFilter
{
    bool unread_only = false;
    int limit = 50;
    int offset = 0;
    std::string user_id; // BUG-036: empty = all (admin/legacy); otherwise scoped
};

class NotificationRepository
{
  public:
    Notification create(const std::string& kind, const std::string& payload_json, const std::string& user_id = "");
    std::vector<Notification> list(const NotificationFilter& f);
    void mark_read(const std::string& id, const std::string& user_id = "");
    void mark_all_read(const std::string& user_id = "");
    int64_t unread_count(const std::string& user_id = "");
};

} // namespace acadia
