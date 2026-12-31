#pragma once
// orchestration/Scheduler.h — fires scheduled runs on cron intervals.
#include "services/RunService.h"
#include "services/ScheduleService.h"
#include "services/TemplateService.h"

#include <atomic>
#include <thread>

namespace acadia::orchestration
{

class Scheduler
{
  public:
    Scheduler(ScheduleService& schedule_svc, RunService& run_svc, TemplateService* template_svc = nullptr);
    ~Scheduler();

    void start();
    void stop();

  private:
    void loop();

    ScheduleService& schedule_svc_;
    RunService& run_svc_;
    TemplateService* template_svc_ = nullptr;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace acadia::orchestration
