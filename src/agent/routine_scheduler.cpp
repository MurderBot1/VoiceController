#include "agent/routine_scheduler.h"

#include <chrono>
#include <ctime>

#include "agent/routines.h"
#include "platform/running_apps.h"
#include "util.h"

namespace vc::routines {

Scheduler::Scheduler(const tools::Registry& registry, Notify notify)
    : registry_(registry), notify_(std::move(notify)), thread_([this] { loop(); }) {}

Scheduler::~Scheduler() {
    { std::lock_guard<std::mutex> lk(mu_); stop_ = true; }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Scheduler::loop() {
    TriggerState state;
    std::unique_lock<std::mutex> lk(mu_);
    while (!cv_.wait_for(lk, std::chrono::seconds(10), [this] { return stop_; })) {
        lk.unlock();
        try {
            auto all = load();
            bool need_apps = false;
            for (auto& r : all) need_apps |= !r.app.empty();
            std::set<std::string> running;
            if (need_apps) running = platform::running_apps();

            std::time_t t = std::time(nullptr);
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &t);
#else
            localtime_r(&t, &tm);
#endif
            char hhmm[8] = {}, day[16] = {};
            std::strftime(hhmm, sizeof(hhmm), "%H:%M", &tm);
            std::strftime(day, sizeof(day), "%Y-%m-%d", &tm);

            for (auto& r : due(all, hhmm, day, running, state)) {
                std::string report = run(registry_, r, true);
                log("routine '%s' triggered: %s", r.name.c_str(), report.c_str());
                if (notify_) notify_(r.name, report);
            }
        } catch (const std::exception& e) {
            log("routine scheduler: %s", e.what());
        }
        lk.lock();
    }
}

}  // namespace vc::routines
