#pragma once
// In-memory timers and reminders (Windows). They live as long as the app does.
#include <functional>
#include <string>
#include <vector>

namespace vc::tools::timers {

struct Info {
    int id = 0;
    long long seconds_left = 0;
    std::string message;
};

// How a due timer is announced (called on the timer thread). Null restores the default message box.
void set_notifier(std::function<void(const std::string& title, const std::string& text)> notify);
int add(long long milliseconds, const std::string& message);
bool cancel(int id);
std::vector<Info> list();

}  // namespace vc::tools::timers
