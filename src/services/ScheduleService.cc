#include "services/ScheduleService.h"
#include "util/Cron.h"
#include "util/Errors.h"
#include "util/Time.h"

#include <chrono>
#include <sstream>

namespace acadia
{

Schedule ScheduleService::create(const Schedule& s, const std::string& actor_user_id)
{
    // BUG-041: require exactly one of cron/run_at and validate the cron.
    if (s.cron_expression.empty() == s.run_at.empty()) {
        throw ValidationError("exactly one of cron_expression or run_at must be set");
    }
    if (!s.cron_expression.empty() &&
        util::cron_next_occurrence(s.cron_expression, util::utc_now_iso8601()).empty()) {
        throw ValidationError("invalid cron expression: " + s.cron_expression);
    }
    Schedule copy = s;
    copy.created_by = actor_user_id;
    if (!copy.cron_expression.empty() && copy.next_run_at.empty()) {
        copy.next_run_at = compute_next_run(copy.cron_expression);
    }
    // BUG-009: a one-time schedule uses run_at as its next_run_at so list_due
    // (which filters next_run_at <= now) can ever fire it.
    if (copy.cron_expression.empty() && !copy.run_at.empty() && copy.next_run_at.empty()) {
        copy.next_run_at = copy.run_at;
    }
    auto created = repo_.create(copy);
    audit_repo_.log(actor_user_id, "schedule.created", "schedule", created.id, "{}");
    return created;
}

Schedule ScheduleService::get(const std::string& id)
{
    auto opt = repo_.find_by_id(id);
    if (!opt)
        throw NotFoundError("schedule " + id);
    return *opt;
}

std::vector<Schedule> ScheduleService::list_enabled()
{
    return repo_.list_enabled();
}

std::vector<Schedule> ScheduleService::list_all()
{
    return repo_.list_all();
}

Schedule ScheduleService::update(const Schedule& s, const std::string& actor_user_id)
{
    Schedule copy = s;
    // BUG-041/075: validate the cron and recompute next_run_at when the cron
    // expression changes.
    if (copy.cron_expression.empty() == copy.run_at.empty()) {
        throw ValidationError("exactly one of cron_expression or run_at must be set");
    }
    if (!copy.cron_expression.empty()) {
        auto next = util::cron_next_occurrence(copy.cron_expression, util::utc_now_iso8601());
        if (next.empty())
            throw ValidationError("invalid cron expression: " + copy.cron_expression);
        copy.next_run_at = next;
    } else if (!copy.run_at.empty()) {
        copy.next_run_at = copy.run_at;
    }
    repo_.update(copy);
    audit_repo_.log(actor_user_id, "schedule.updated", "schedule", s.id, "{}");
    return get(s.id);
}

void ScheduleService::set_enabled(const std::string& id, bool enabled, const std::string& actor_user_id)
{
    repo_.set_enabled(id, enabled);
    audit_repo_.log(actor_user_id, enabled ? "schedule.enabled" : "schedule.disabled", "schedule", id, "{}");
}

void ScheduleService::remove(const std::string& id, const std::string& actor_user_id)
{
    repo_.remove(id);
    audit_repo_.log(actor_user_id, "schedule.deleted", "schedule", id, "{}");
}

std::vector<Schedule> ScheduleService::get_due_schedules()
{
    return repo_.list_due(util::utc_now_iso8601());
}

void ScheduleService::record_fired(const std::string& id, const std::string& next_run_at)
{
    repo_.record_run(id, next_run_at);
}

// Real cron next-run computation (5-field cron, UTC) via util/Cron.
std::string ScheduleService::compute_next_run(const std::string& cron_expr)
{
    auto next = util::cron_next_occurrence(cron_expr, util::utc_now_iso8601());
    if (next.empty()) {
        // BUG-041: invalid cron — return empty; callers validate and reject,
        // rather than firing every minute.
        return {};
    }
    return next;
}

} // namespace acadia
