#include "services/RunService.h"
#include "util/Errors.h"
#include "util/JsonPayload.h"
#include "db/DbClient.h"
#include <drogon/orm/DbClient.h>
#include <json/json.h>
#include <sstream>
#include "util/ResultConvert.h"

#include <spdlog/spdlog.h>

#include <mutex>
#include <stdexcept>

namespace acadia
{

// IVV-027/028: serialise a Run row to JSON for the live-run SSE contract.
// Kept in sync with the Dashboard's LiveRun type (webui/lib/live-run/types.ts).
static Json::Value run_to_live_json(const Run& r)
{
    Json::Value v;
    v["id"] = r.id;
    v["name"] = r.name;
    v["mode"] = r.mode;
    v["status"] = r.status;
    v["error_message"] = r.error_message;
    v["created_at"] = r.created_at;
    v["started_at"] = r.started_at;
    v["ended_at"] = r.ended_at;
    return v;
}

// IVV-027/028: serialise a Result row to the Dashboard LiveResult shape.
// Kept in sync with webui/lib/live-run/types.ts LiveResult.
static Json::Value result_to_live_json(const Result& r)
{
    Json::Value o;
    o["id"] = r.id;
    o["run_id"] = r.run_id;
    o["module_id"] = r.module_id;
    o["module_version"] = r.module_version;
    o["test_id"] = r.test_id;
    o["name"] = r.test_name;
    o["sequence"] = static_cast<Json::Int64>(r.sequence);
    o["timestamp"] = r.timestamp;
    o["duration_ns"] = static_cast<Json::Int64>(r.duration_ns);
    o["status"] = util::status_to_string(r.status);
    o["severity"] = util::severity_to_string(r.severity);
    o["error_message"] = r.error_message;
    o["mode"] = r.mode;
    o["reason"] = util::parse_typed_map_json(r.reason_json);
    o["metrics"] = util::parse_typed_map_json(r.metrics_json);
    o["monitoring"] = util::parse_typed_map_json(r.monitoring_json);
    o["event"] = util::parse_typed_map_json(r.event_json);
    o["parent_id"] = (!r.parent_id || r.parent_id->empty()) ? Json::Value() : Json::Value(*r.parent_id);
    return o;
}

static std::string to_json_text(const Json::Value& v)
{
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    return Json::writeString(w, v);
}

Run RunService::start_run(const std::string& config_snapshot_json, const std::string& mode, const std::string& name, const std::string& actor_user_id)
{
    Run r;
    r.name = name.empty() ? "Run" : name;
    r.test_config_snapshot_json = config_snapshot_json;
    r.mode = mode;
    r.status = "queued";
    r.created_by = actor_user_id;
    auto created = run_repo_.create(r);
    audit_repo_.log(actor_user_id, "run.created", "run", created.id, "{}");
    spdlog::info("run: created id={} mode={}", created.id, mode);
    return created;
}

Run RunService::get_run(const std::string& id)
{
    auto opt = run_repo_.find_by_id(id);
    if (!opt)
        throw NotFoundError("run " + id);
    return *opt;
}

std::vector<Run> RunService::list_runs(const RunFilter& f)
{
    return run_repo_.list(f);
}

void RunService::mark_running(const std::string& run_id)
{
    run_repo_.set_started(run_id);
    audit_repo_.log("", "run.started", "run", run_id, "{}");
    spdlog::info("run: started id={}", run_id);
    // IVV-027/028: live viewers see the run transition to running.
    broadcast_run_event(run_id, "run.start", "{\"run_id\":\"" + run_id + "\",\"status\":\"running\"}");
    // Notify every module that has landed results or is configured for this
    // run; the Dashboard shows each as running until the run completes.
    try {
        const auto run = run_repo_.find_by_id(run_id);
        if (run) {
            Json::Value snap;
            Json::CharReaderBuilder rb;
            std::string errs;
            std::istringstream in{run->test_config_snapshot_json};
            if (Json::parseFromStream(rb, in, &snap, &errs) && snap.isObject() && snap["modules"].isArray()) {
                for (const auto& m : snap["modules"]) {
                    std::string mid = m.isObject() && m.isMember("module_id") && m["module_id"].isString() ? m["module_id"].asString() : "";
                    if (mid.empty()) continue;
                    Json::Value ev;
                    ev["module_id"] = mid;
                    ev["state"] = "running";
                    broadcast_run_event(run_id, "module.transition", to_json_text(ev));
                }
            }
        }
    } catch (...) {
    }
}

Result RunService::ingest_result(const Result& r)
{
    // BUG-084: guard against UNSPECIFIED (0) status which violates the DB CHECK.
    if (r.status <= 0) {
        throw ValidationError("result status must not be UNSPECIFIED (0)");
    }
    auto saved = result_repo_.insert(r);
    broadcast_result(r.run_id, saved);
    return saved;
}

Result RunService::ingest_test_result(const hal::common::TestResult& tr, const std::string& run_id, const std::string& module_version, const std::string& mode)
{
    // Guard: reject UNSPECIFIED status — the Client should never produce this.
    if (tr.output().status() == hal::common::TEST_STATUS_UNSPECIFIED) {
        throw ValidationError("TestResult.output.status must not be UNSPECIFIED");
    }

    Result r = util::proto_to_result(tr, run_id, module_version, mode);
    auto saved = result_repo_.insert(r);

    spdlog::debug("run: ingested result run_id={} module_id={} test_id={} status={}", run_id, saved.module_id, saved.test_id, saved.status);

    broadcast_result(run_id, saved);

    // BUG-034: evaluate metric thresholds (thresholds table) and emit
    // notifications for crossings.  Non-fatal: evaluation errors must never
    // break result ingestion.
    try {
        threshold_svc_.evaluate(saved);
    }
    catch (const std::exception& e) {
        spdlog::warn("run: threshold evaluation failed run_id={}: {}", run_id, e.what());
    }

    // BUG-034/054: evaluate alert_rules for this (module_id, field_path).
    try {
        auto db = db::get_db_client();
        auto rules = db->execSqlSync(
            "SELECT id, field_path, operator, threshold, severity FROM alert_rules "
            "WHERE module_id=$1 AND enabled=TRUE", saved.module_id.c_str());
        if (!rules.empty()) {
            Json::Value metrics = util::parse_typed_map_json(saved.metrics_json);
            for (const auto& row : rules) {
                std::string fp = row["field_path"].as<std::string>();
                if (!metrics.isMember(fp)) continue;
                // TypedValue: {type,value}
                const auto& tv = metrics[fp];
                double val = tv.isMember("value") ? tv["value"].asDouble() : 0.0;
                double thr = row["threshold"].as<double>();
                std::string op = row["operator"].as<std::string>();
                bool crossed = (op == ">" && val > thr) || (op == "<" && val < thr) ||
                               (op == ">=" && val >= thr) || (op == "<=" && val <= thr) ||
                               (op == "==" && val == thr);
                if (crossed) {
                    notif_repo_.create("alert.rule_triggered",
                        util::json_object({{"run_id", saved.run_id}, {"module_id", saved.module_id},
                                           {"field_path", fp}, {"operator", op},
                                           {"threshold", std::to_string(thr)},
                                           {"severity", row["severity"].as<std::string>()},
                                           {"result_id", saved.id}}));
                }
            }
        }
    }
    catch (const std::exception& e) {
        spdlog::warn("run: alert rule evaluation failed run_id={}: {}", run_id, e.what());
    }

    return saved;
}

// static
bool RunService::is_terminal_failure(int16_t status, int16_t severity)
{
    // FAIL=2, ERROR=3, TIMEOUT=4 with ERROR=3 or CRITICAL=4 severity.
    bool bad_status = (status == 2 || status == 3 || status == 4);
    bool bad_severity = (severity == 3 || severity == 4);
    return bad_status && bad_severity;
}

// static
bool RunService::is_warning(int16_t status, int16_t severity)
{
    // FAIL=2 or ERROR=3 with WARNING=2 severity.
    bool bad_status = (status == 2 || status == 3);
    return bad_status && (severity == 2);
}

// static
std::string RunService::module_badge(const RunModuleSummary& s, bool module_enabled_in_run)
{
    if (!module_enabled_in_run || s.result_count == 0)
        return "NEVER";

    switch (s.last_status) {
    case 1:
        return "PASS"; // TEST_STATUS_PASS
    case 2:
        return "FAIL"; // TEST_STATUS_FAIL
    case 3:
        return "FAIL"; // TEST_STATUS_ERROR → treat as FAIL badge
    case 4:
        return "FAIL"; // TEST_STATUS_TIMEOUT → treat as FAIL badge
    case 5:
        return "ABORTED"; // TEST_STATUS_ABORTED
    case 7:
        return "NEVER"; // TEST_STATUS_SKIPPED → counts as no result
    default:
        return "NEVER";
    }
}

void RunService::complete_run(const std::string& run_id, const std::string& status, const std::string& error)
{
    // BUG-038: do not overwrite an already-terminal status (e.g. a late terminal
    // batch must not resurrect a cancelled run).
    if (!run_repo_.set_status_if(run_id, status, "queued,running,paused", error)) {
        spdlog::warn("run: complete_run ignored for {} — not in an active state", run_id);
        return;
    }
    audit_repo_.log("", "run." + status, "run", run_id, error.empty() ? "{}" : util::json_object({{"error", error}}));
    spdlog::info("run: {} id={}", status, run_id);

    if (status == "completed" || status == "failed") {
        std::string kind = (status == "failed") ? "run.failed" : "run.completed";
        notif_repo_.create(kind, util::json_object({{"run_id", run_id}, {"status", status}}));
    } else if (status == "cancelled") {
        notif_repo_.create("run.aborted", util::json_object({{"run_id", run_id}}));
        audit_repo_.log("", "run.aborted_with_partial_results", "run", run_id, "{}");
    }

    // IVV-027/028: live viewers see the terminal run state.
    {
        try {
            auto run = run_repo_.find_by_id(run_id);
            Json::Value ev;
            ev["type"] = "run.complete";
            ev["run"] = run ? run_to_live_json(*run) : Json::Value(Json::objectValue);
            ev["total"] = 0;
            broadcast_run_event(run_id, "run.complete", to_json_text(ev));
        } catch (...) {
        }
    }

    // SRV-032: let the RunDispatcher advance multi-module runs.
    if (run_completed_cb_) run_completed_cb_(run_id, status);
}

void RunService::set_run_completed_cb(std::function<void(const std::string&, const std::string&)> cb)
{
    run_completed_cb_ = std::move(cb);
}

void RunService::set_control_handler(std::function<void(const std::string&, const std::string&)> cb)
{
    control_handler_ = std::move(cb);
}

void RunService::cancel_run(const std::string& run_id, const std::string& actor_user_id)
{
    // BUG-028: only queued/running/paused runs may be cancelled.
    if (!run_repo_.set_status_if(run_id, "cancelled", "queued,running,paused")) {
        throw ValidationError("run cannot be cancelled in its current state: " + run_id);
    }
    audit_repo_.log(actor_user_id, "run.cancelled", "run", run_id, "{}");
    // IVV-027/028: live viewers see the terminal cancelled state.
    {
        Json::Value ev;
        ev["type"] = "run.complete";
        ev["run"] = Json::Value(Json::objectValue);
        ev["run"]["id"] = run_id;
        ev["run"]["status"] = "cancelled";
        ev["total"] = 0;
        broadcast_run_event(run_id, "run.complete", to_json_text(ev));
    }
    // SRV-033: also stop the run on the device.
    if (control_handler_) control_handler_("stop", run_id);
}

void RunService::pause_run(const std::string& run_id, const std::string& actor_user_id)
{
    // BUG-028: only a running run can be paused.
    if (!run_repo_.set_status_if(run_id, "paused", "running")) {
        throw ValidationError("run cannot be paused in its current state: " + run_id);
    }
    audit_repo_.log(actor_user_id, "run.paused", "run", run_id, "{}");
    {
        Json::Value ev;
        ev["run_id"] = run_id;
        ev["status"] = "paused";
        broadcast_run_event(run_id, "run.start", to_json_text(ev));
    }
    // SRV-033: also pause the run on the device.
    if (control_handler_) control_handler_("pause", run_id);
}

void RunService::resume_run(const std::string& run_id, const std::string& actor_user_id)
{
    // BUG-028: only a paused run can be resumed.
    if (!run_repo_.set_status_if(run_id, "running", "paused")) {
        throw ValidationError("run cannot be resumed in its current state: " + run_id);
    }
    audit_repo_.log(actor_user_id, "run.resumed", "run", run_id, "{}");
    {
        Json::Value ev;
        ev["run_id"] = run_id;
        ev["status"] = "running";
        broadcast_run_event(run_id, "run.start", to_json_text(ev));
    }
    // SRV-033: also resume the run on the device.
    if (control_handler_) control_handler_("resume", run_id);
}

uint64_t RunService::subscribe_results(const std::string& run_id, ResultSubscriber cb)
{
    std::lock_guard<std::mutex> lock{subs_mutex_};
    uint64_t id = next_sub_id_++;
    subs_[id] = std::move(cb);
    run_subs_[run_id].push_back(id);
    return id;
}

std::size_t RunService::subscriber_count() const
{
    std::lock_guard<std::mutex> lock{subs_mutex_};
    return subs_.size();
}

void RunService::unsubscribe_results(uint64_t sub_id)
{
    std::lock_guard<std::mutex> lock{subs_mutex_};
    subs_.erase(sub_id);
    for (auto& [rid, ids] : run_subs_) {
        ids.erase(std::remove(ids.begin(), ids.end(), sub_id), ids.end());
    }
}

uint64_t RunService::subscribe_run_events(const std::string& run_id, RunEventSubscriber cb)
{
    std::lock_guard<std::mutex> lock{subs_mutex_};
    uint64_t id = next_sub_id_++;
    run_event_subs_[id] = std::move(cb);
    run_event_index_[run_id].push_back(id);
    return id;
}

void RunService::unsubscribe_run_events(uint64_t sub_id)
{
    std::lock_guard<std::mutex> lock{subs_mutex_};
    run_event_subs_.erase(sub_id);
    for (auto& [rid, ids] : run_event_index_) {
        ids.erase(std::remove(ids.begin(), ids.end(), sub_id), ids.end());
    }
}

void RunService::broadcast_run_event(const std::string& run_id, const std::string& event, const std::string& data_json)
{
    std::vector<RunEventSubscriber> cbs;
    {
        std::lock_guard<std::mutex> lock{subs_mutex_};
        auto it = run_event_index_.find(run_id);
        if (it == run_event_index_.end()) return;
        for (uint64_t sid : it->second) {
            auto sit = run_event_subs_.find(sid);
            if (sit != run_event_subs_.end()) cbs.push_back(sit->second);
        }
    }
    for (auto& cb : cbs) {
        try { cb(event, data_json); } catch (...) {}
    }
}

void RunService::broadcast_result(const std::string& run_id, const Result& r)
{
    // BUG-055: snapshot the callbacks under the lock and invoke them unlocked
    // so a slow subscriber (or one that unsubscribes) cannot stall/deadlock
    // all broadcasts.
    std::vector<ResultSubscriber> cbs;
    {
        std::lock_guard<std::mutex> lock{subs_mutex_};
        auto it = run_subs_.find(run_id);
        if (it == run_subs_.end())
            return;
        cbs.reserve(it->second.size());
        for (uint64_t sub_id : it->second) {
            auto sit = subs_.find(sub_id);
            if (sit != subs_.end())
                cbs.push_back(sit->second);
        }
    }
    for (auto& cb : cbs) {
        try {
            cb(r);
        }
        catch (...) {
        }
    }
    // IVV-027/028: also emit the Dashboard live-run `result` event.
    broadcast_run_event(r.run_id, "result", to_json_text(result_to_live_json(r)));
}

std::vector<Result> RunService::get_results(const ResultFilter& f)
{
    return result_repo_.list(f);
}

std::optional<Result> RunService::get_result(const std::string& id)
{
    return result_repo_.find_by_id(id);
}

std::vector<RunModuleSummary> RunService::get_module_summaries(const std::string& run_id)
{
    return result_repo_.find_last_per_module(run_id);
}

std::vector<TrendPoint> RunService::get_module_trend(const std::string& module_id, const std::string& test_id, const std::string& field,
                                                     const std::string& from_ts, const std::string& to_ts)
{
    return result_repo_.find_module_trend(module_id, test_id, field, from_ts, to_ts);
}

std::vector<double> RunService::get_distribution(const std::string& module_id, const std::string& test_id, const std::string& field,
                                                 const std::vector<std::string>& run_ids)
{
    return result_repo_.find_distribution(module_id, test_id, field, run_ids);
}

std::vector<CompareEntry> RunService::get_compare(const std::string& run_a, const std::string& run_b)
{
    return result_repo_.find_for_compare(run_a, run_b);
}

std::vector<Result> RunService::get_subtests(const std::string& parent_id)
{
    return result_repo_.get_subtests(parent_id);
}

Run RunService::rerun(const std::string& run_id, const std::string& actor_user_id)
{
    auto orig = get_run(run_id);
    return start_run(orig.test_config_snapshot_json, orig.mode, "Rerun of " + orig.name, actor_user_id);
}

void RunService::set_baseline(const std::string& run_id, const std::string& actor_user_id)
{
    auto run = get_run(run_id);
    run_repo_.set_baseline(run_id, run.mode);
    audit_repo_.log(actor_user_id, "run.baseline_set", "run", run_id, "{}");
}

void RunService::delete_run(const std::string& run_id, const std::string& actor_user_id)
{
    // BUG-029: only terminal runs may be deleted; 404-style error otherwise.
    if (!run_repo_.remove_if_terminal(run_id)) {
        throw NotFoundError("run " + run_id + " (or it is not in a terminal state)");
    }
    audit_repo_.log(actor_user_id, "run.deleted", "run", run_id, "{}");
}

int RunService::reconcile_stale_runs()
{
    int count = 0;
    // BUG-086: only mark in-progress ('running') runs as failed; queued runs
    // have not been dispatched yet and can still be picked up.
    for (const char* stale_status : {"running"}) {
        RunFilter f;
        f.status = stale_status;
        auto stale = run_repo_.list(f);
        for (const auto& r : stale) {
            run_repo_.update_status(r.id, "failed", "Server restarted — run was interrupted");
            ++count;
        }
    }
    return count;
}

} // namespace acadia
