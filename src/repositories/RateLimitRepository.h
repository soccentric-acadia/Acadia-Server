#pragma once
// SEC-025: persistent login throttle shared across instances.
#include <string>

namespace acadia
{

class RateLimitRepository
{
  public:
    // Record one attempt for (bucket_kind, bucket_key) within a 60 s window.
    // Returns true when the attempt is allowed (<= limit), false if over.
    bool allow_login_ip(const std::string& ip, int limit);

    // Returns true when the username is currently locked out.
    bool is_locked(const std::string& username);

    // Record a consecutive failure for the username; locks after `threshold`
    // failures for `lock_seconds`.
    void record_failure(const std::string& username, int threshold, int lock_seconds);

    // Clear failures for the username (successful login).
    void clear_failures(const std::string& username);
};

} // namespace acadia
