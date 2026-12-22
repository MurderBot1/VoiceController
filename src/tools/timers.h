#pragma once
// Timers and reminders, kept in <app data>/timers.json so they survive restarts and updates. Nothing goes off until
// start(); whatever fell due while the app was not running is then reported as missed.
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "tools/timer_logic.h"

namespace vc::tools::timers {

// Called on the timer thread for each alert. Must not call back into this module.
using Notify = std::function<void(const Alert&)>;

void start(Notify notify);
void stop();  // nothing goes off (and no callback runs) once this returns; the reminders stay saved

struct Added {
    Entry entry;       // id 0 = not added
    std::string error;  // why it was not added
};
// `e.id` is assigned here. A new entry is saved before this returns.
Added add(Entry e);
// Repeats a reminder that has gone off, `seconds` from now. id 0 = the latest one.
Added snooze(int id, long long seconds);
bool cancel(int id);
std::vector<Entry> list();  // soonest first

long long now_ms();
void set_storage_path_for_tests(const std::filesystem::path& p);  // also forgets what was loaded

}  // namespace vc::tools::timers
