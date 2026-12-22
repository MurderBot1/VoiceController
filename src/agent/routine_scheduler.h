#pragma once
// Background thread that runs routines whose trigger fired (safe-tier steps only).
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "tools/registry.h"

namespace vc::routines {

class Scheduler {
public:
    using Notify = std::function<void(const std::string& routine, const std::string& report)>;
    // `registry` must outlive the scheduler. `notify` is called on the scheduler thread.
    Scheduler(const tools::Registry& registry, Notify notify);
    ~Scheduler();  // stops and joins

private:
    void loop();

    const tools::Registry& registry_;
    Notify notify_;
    std::mutex mu_;
    std::condition_variable cv_;
    bool stop_ = false;
    std::thread thread_;
};

}  // namespace vc::routines
