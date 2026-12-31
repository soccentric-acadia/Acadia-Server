#pragma once
// services/NotificationService.h — in-app notifications + optional email.
#include "config/Settings.h"
#include "repositories/NotificationRepository.h"
#include <string>
#include <vector>

namespace acadia
{

class NotificationService
{
  public:
    explicit NotificationService(const SmtpSettings& smtp);

    void emit(const std::string& kind, const std::string& payload_json, const std::string& user_id = "");

    std::vector<Notification> list(const NotificationFilter& f);
    void mark_read(const std::string& id, const std::string& user_id = "");
    void mark_all_read(const std::string& user_id = "");
    int64_t unread_count(const std::string& user_id = "");

  private:
    SmtpSettings smtp_;
    NotificationRepository repo_;

    void send_email(const std::string& subject, const std::string& body);
};

} // namespace acadia
