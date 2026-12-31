#include "services/NotificationService.h"
#include <spdlog/spdlog.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstring>
#include <sstream>

namespace acadia
{

NotificationService::NotificationService(const SmtpSettings& smtp) : smtp_(smtp)
{
}

void NotificationService::emit(const std::string& kind, const std::string& payload_json, const std::string& user_id)
{
    repo_.create(kind, payload_json, user_id);

    // Email delivery if configured and kind matches a notification event.
    if (smtp_.host.empty())
        return;

    bool send = (kind == "run.failed" || kind == "test.failure" || kind == "ota.failed");
    if (send) {
        send_email("Acadia notification: " + kind, "Event: " + kind + "\nPayload: " + payload_json);
    }
}

std::vector<Notification> NotificationService::list(const NotificationFilter& f)
{
    return repo_.list(f);
}

void NotificationService::mark_read(const std::string& id, const std::string& user_id)
{
    repo_.mark_read(id, user_id);
}

void NotificationService::mark_all_read(const std::string& user_id)
{
    repo_.mark_all_read(user_id);
}

int64_t NotificationService::unread_count(const std::string& user_id)
{
    return repo_.unread_count(user_id);
}

void NotificationService::send_email(const std::string& subject, const std::string& body)
{
    // BUG-065: minimal SMTP send (plaintext).  If ACADIA_SMTP_TO is empty or the
    // host is unset, just log.  TLS (STARTTLS) is not performed here — configure
    // a local relay or set ACADIA_SMTP_TLS=0 when using this path.
    if (smtp_.to.empty() || smtp_.host.empty()) {
        spdlog::info("notification: email not sent (smtp.to/host unset) subject='{}'", subject);
        return;
    }
    // Resolve and connect.
    addrinfo hints{}, *res = nullptr;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    const std::string port_s = std::to_string(smtp_.port);
    if (::getaddrinfo(smtp_.host.c_str(), port_s.c_str(), &hints, &res) != 0 || !res) {
        spdlog::warn("notification: smtp resolve failed for {}", smtp_.host);
        return;
    }
    int sock = -1;
    for (addrinfo* p = res; p; p = p->ai_next) {
        sock = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (sock < 0) continue;
        if (::connect(sock, p->ai_addr, p->ai_addrlen) == 0) break;
        ::close(sock);
        sock = -1;
    }
    ::freeaddrinfo(res);
    if (sock < 0) {
        spdlog::warn("notification: smtp connect failed {}:{}", smtp_.host, smtp_.port);
        return;
    }
    auto send_line = [&](const std::string& line) {
        std::string l = line + "\r\n";
        ::send(sock, l.data(), l.size(), 0);
    };
    auto read_reply = [&]() -> std::string {
        char buf[512];
        ssize_t n = ::recv(sock, buf, sizeof(buf) - 1, 0);
        if (n <= 0) return "";
        buf[n] = '\0';
        return std::string(buf);
    };
    (void)read_reply(); // 220 greeting
    send_line("EHLO localhost");
    (void)read_reply();
    // Authenticated SMTP is not supported by this minimal client; use a local
    // relay or an unauthenticated SMTP host.  (BUG-065)
    send_line("MAIL FROM:<" + smtp_.from + ">");
    (void)read_reply();
    send_line("RCPT TO:<" + smtp_.to + ">");
    (void)read_reply();
    send_line("DATA");
    (void)read_reply();
    std::ostringstream msg;
    msg << "Subject: " << subject << "\r\n";
    msg << "From: " << smtp_.from << "\r\n";
    msg << "To: " << smtp_.to << "\r\n\r\n";
    msg << body << "\r\n.\r\n";
    send_line(msg.str());
    (void)read_reply();
    send_line("QUIT");
    ::close(sock);
    spdlog::info("notification: email sent to {} subject='{}'", smtp_.to, subject);
}

} // namespace acadia
