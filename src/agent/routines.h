#pragma once
// Routines: named sequences of tool calls ("gaming mode"), stored in <app data>/routines.json. Every step goes through
// the same safety gate as a direct call. A routine may have a trigger (a time of day, or an app starting); unattended
// runs only perform safe-tier steps.
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "tools/registry.h"

namespace vc::routines {

struct Step {
    std::string tool;
    tools::json args = tools::json::object();
};

struct Routine {
    std::string name, description;
    std::vector<Step> steps;
    std::string at;   // trigger: "HH:MM" every day ("" = none)
    std::string app;  // trigger: process name, lower case without ".exe" ("" = none)
};

constexpr size_t kMaxRoutines = 30;
constexpr size_t kMaxSteps = 20;

std::vector<Routine> load();
bool find(const std::string& name, Routine& out);  // by name, ignoring case and punctuation
bool upsert(const Routine& r, std::string* error);
bool remove(const std::string& name, std::string* error);

// Builds a Routine from the arguments of save_routine, checking every step against the registry.
bool parse(const tools::json& args, const tools::Registry& reg, Routine& out, std::string* error);

std::string normalize_time(const std::string& s);  // "7:05" -> "07:05"; "" if not a 24 h time
std::string normalize_app(const std::string& s);   // "Steam.EXE" -> "steam"

// Full, untruncated listing for the confirmation prompt and list_routines.
std::string describe(const Routine& r, const tools::Registry& reg);

// Whether a step may run with nobody there to watch.
bool allowed_unattended(const tools::Registry& reg, const std::string& tool);

// Runs the steps in order. Attended: confirm-tier steps ask through the current CallContext, and a declined step stops
// the routine. Unattended: anything that is not safe tier is skipped.
std::string run(const tools::Registry& reg, const Routine& r, bool unattended);

std::string prompt_section();  // routine names, "" when there are none

// ---- triggers
struct TriggerState {
    std::map<std::string, std::string> fired_on;  // routine+time -> day it last fired
    std::map<std::string, bool> app_running;      // routine+app -> seen running at the last check
};
// Routines whose trigger fired since the last check. The first check of an app trigger only records what is running.
std::vector<Routine> due(const std::vector<Routine>& all, const std::string& hhmm, const std::string& day,
                         const std::set<std::string>& running, TriggerState& state);

void set_storage_path_for_tests(const std::filesystem::path& p);

}  // namespace vc::routines
