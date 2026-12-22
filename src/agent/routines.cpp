#include "agent/routines.h"

#include <algorithm>
#include <cctype>
#include <mutex>

#include "agent/memory.h"
#include "tools/invoke.h"
#include "util.h"

namespace vc::routines {
using tools::json;
namespace fs = std::filesystem;

namespace {
std::mutex g_mu;
fs::path g_override;
fs::path storage_path() { return g_override.empty() ? app_dir() / "routines.json" : g_override; }

// Comparison key: letters and digits only, lower case (speech recognition varies punctuation and case).
std::string key_of(const std::string& s) {
    std::string out;
    for (unsigned char c : s)
        if (std::isalnum(c) || c >= 128) out += (char)std::tolower(c);
    return out;
}

std::string one_line(const std::string& s) {
    std::string out;
    for (char c : s) out += ((unsigned char)c < 32) ? ' ' : c;
    return trim(out);
}

std::string str(const json& j, const char* k) {
    return j.is_object() && j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string();
}

std::vector<Routine> load_unlocked() {
    std::vector<Routine> out;
    std::string text;
    if (!read_text_file(storage_path(), text)) return out;
    json j = json::parse(text, nullptr, false);
    if (!j.is_object() || !j.contains("routines") || !j["routines"].is_array()) return out;
    for (auto& e : j["routines"]) {
        if (!e.is_object() || !e.contains("steps") || !e["steps"].is_array()) continue;
        Routine r;
        r.name = one_line(str(e, "name"));
        r.description = one_line(str(e, "description"));
        r.at = normalize_time(str(e, "at"));
        r.app = normalize_app(str(e, "app"));
        for (auto& s : e["steps"]) {
            Step st;
            st.tool = str(s, "tool");
            if (s.is_object() && s.contains("args") && s["args"].is_object()) st.args = s["args"];
            if (!st.tool.empty() && r.steps.size() < kMaxSteps) r.steps.push_back(std::move(st));
        }
        if (!key_of(r.name).empty() && !r.steps.empty() && out.size() < kMaxRoutines) out.push_back(std::move(r));
    }
    return out;
}

bool save_unlocked(const std::vector<Routine>& all) {
    json arr = json::array();
    for (auto& r : all) {
        json steps = json::array();
        for (auto& s : r.steps) steps.push_back({{"tool", s.tool}, {"args", s.args}});
        arr.push_back({{"name", r.name}, {"description", r.description}, {"steps", steps}, {"at", r.at}, {"app", r.app}});
    }
    return write_text_file(storage_path(),
                           json{{"version", 1}, {"routines", arr}}.dump(2, ' ', false, json::error_handler_t::replace));
}

// Tools that must not be a step: routines calling routines, and anything that changes what the assistant knows or can do.
bool forbidden_step(const std::string& t) {
    for (const char* n : {"run_routine", "save_routine", "delete_routine", "remember", "forget", "create_skill", "create_tool",
                          "delete_tool", "start_watching", "stop_watching"})
        if (t == n) return true;
    return false;
}

std::string clip(const std::string& s, size_t n) { return s.size() <= n ? s : s.substr(0, n) + "..."; }
}  // namespace

void set_storage_path_for_tests(const fs::path& p) { std::lock_guard<std::mutex> lk(g_mu); g_override = p; }

std::vector<Routine> load() { std::lock_guard<std::mutex> lk(g_mu); return load_unlocked(); }

bool find(const std::string& name, Routine& out) {
    std::string k = key_of(name);
    for (auto& r : load())
        if (key_of(r.name) == k) { out = r; return true; }
    return false;
}

bool upsert(const Routine& r, std::string* error) {
    auto fail = [&](const char* m) { if (error) *error = m; return false; };
    std::lock_guard<std::mutex> lk(g_mu);
    auto all = load_unlocked();
    auto it = std::find_if(all.begin(), all.end(), [&](const Routine& x) { return key_of(x.name) == key_of(r.name); });
    if (it != all.end()) *it = r;
    else {
        if (all.size() >= kMaxRoutines) return fail("Too many routines; delete one first.");
        all.push_back(r);
    }
    return save_unlocked(all) || fail("Could not save the routines file.");
}

bool remove(const std::string& name, std::string* error) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto all = load_unlocked();
    auto it = std::find_if(all.begin(), all.end(), [&](const Routine& x) { return key_of(x.name) == key_of(name); });
    if (it == all.end()) { if (error) *error = "No routine has that name."; return false; }
    all.erase(it);
    if (!save_unlocked(all)) { if (error) *error = "Could not save the routines file."; return false; }
    return true;
}

std::string normalize_time(const std::string& s) {
    std::string t = trim(s);
    size_t c = t.find(':');
    if (c == std::string::npos || c < 1 || c > 2 || t.size() != c + 3) return {};
    for (size_t i = 0; i < t.size(); ++i)
        if (i != c && !std::isdigit((unsigned char)t[i])) return {};
    if (std::stoi(t.substr(0, c)) > 23 || std::stoi(t.substr(c + 1)) > 59) return {};
    return c == 1 ? "0" + t : t;
}

std::string normalize_app(const std::string& s) {
    std::string t = one_line(s);
    for (auto& ch : t) ch = (char)std::tolower((unsigned char)ch);
    if (t.size() > 4 && t.compare(t.size() - 4, 4, ".exe") == 0) t.resize(t.size() - 4);
    return t;
}

bool parse(const json& args, const tools::Registry& reg, Routine& out, std::string* error) {
    auto fail = [&](const std::string& m) { if (error) *error = m; return false; };
    Routine r;
    r.name = one_line(str(args, "name"));
    r.description = one_line(str(args, "description"));
    if (key_of(r.name).empty() || r.name.size() > 60) return fail("The routine needs a name (up to 60 characters).");
    if (r.description.size() > 300) return fail("The description is too long (300 characters at most).");

    json steps = args.is_object() && args.contains("steps") ? args["steps"] : json();
    if (steps.is_string()) steps = json::parse(steps.get<std::string>(), nullptr, false);
    if (!steps.is_array() || steps.empty())
        return fail("steps must be a JSON array such as [{\"tool\":\"open_app\",\"args\":{\"name\":\"steam\"}}].");
    if (steps.size() > kMaxSteps) return fail("A routine can have at most 20 steps.");

    auto specs = reg.specs();
    for (size_t i = 0; i < steps.size(); ++i) {
        const json& s = steps[i];
        std::string where = "Step " + std::to_string(i + 1) + ": ";
        Step st;
        st.tool = str(s, "tool");
        if (forbidden_step(st.tool)) return fail(where + st.tool + " cannot be part of a routine.");
        auto spec = std::find_if(specs.begin(), specs.end(), [&](const agent::ToolSpec& t) { return t.name == st.tool; });
        if (spec == specs.end()) return fail(where + "there is no tool called '" + st.tool + "'.");
        if (s.contains("args") && !s["args"].is_null()) {
            if (!s["args"].is_object()) return fail(where + "args must be an object.");
            st.args = s["args"];
        }
        if (spec->parameters.contains("required"))
            for (auto& req : spec->parameters["required"])
                if (!st.args.contains(req.get<std::string>()))
                    return fail(where + st.tool + " needs the argument '" + req.get<std::string>() + "'.");
        for (auto& [k, v] : st.args.items())
            if (v.is_string() && memory::looks_like_secret(v.get<std::string>()))
                return fail(where + "it contains something that looks like a secret, which is never stored.");
        r.steps.push_back(std::move(st));
    }

    std::string at = str(args, "trigger_time"), app = str(args, "trigger_app");
    if (!trim(at).empty()) {
        r.at = normalize_time(at);
        if (r.at.empty()) return fail("trigger_time must be a 24 hour time like 07:30.");
    }
    r.app = normalize_app(app);
    out = std::move(r);
    return true;
}

bool allowed_unattended(const tools::Registry& reg, const std::string& tool) {
    // Keyboard and mouse input goes to whatever window happens to be in front, so it needs somebody watching.
    if (tool == "type_text" || tool == "press_hotkey" || tool == "scroll" || forbidden_step(tool)) return false;
    const tools::Tool* t = reg.find(tool);
    return t && t->tier == tools::Tier::Safe;
}

std::string describe(const Routine& r, const tools::Registry& reg) {
    std::string out = "Routine \"" + r.name + "\"";
    if (!r.description.empty()) out += " - " + r.description;
    for (size_t i = 0; i < r.steps.size(); ++i)
        out += "\n" + std::to_string(i + 1) + ". " + r.steps[i].tool + " " +
               r.steps[i].args.dump(-1, ' ', false, json::error_handler_t::replace);
    if (!r.at.empty()) out += "\nRuns by itself every day at " + r.at + ".";
    if (!r.app.empty()) out += "\nRuns by itself when " + r.app + " starts.";
    if (!r.at.empty() || !r.app.empty()) {
        std::string skipped;
        for (size_t i = 0; i < r.steps.size(); ++i)
            if (!allowed_unattended(reg, r.steps[i].tool)) skipped += (skipped.empty() ? "" : ", ") + std::to_string(i + 1);
        if (!skipped.empty()) out += "\nWhen it runs by itself these steps are skipped: " + skipped + ".";
    }
    return out;
}

std::string run(const tools::Registry& reg, const Routine& r, bool unattended) {
    std::string out = "Routine \"" + r.name + "\":";
    const tools::CallContext* ctx = tools::current_call();
    for (size_t i = 0; i < r.steps.size(); ++i) {
        const Step& s = r.steps[i];
        std::string n = std::to_string(i + 1);
        if (ctx && ctx->cancel && ctx->cancel->load()) return out + "\nCancelled before step " + n + ".";
        out += "\n" + n + ". " + s.tool + " -> ";
        if (forbidden_step(s.tool)) { out += "not allowed in a routine"; continue; }
        if (unattended && !allowed_unattended(reg, s.tool)) { out += "skipped (needs you to be there)"; continue; }
        std::string prefix = "Routine \"" + r.name + "\", step " + n + " of " + std::to_string(r.steps.size()) + ":\n";
        tools::Invocation res = tools::invoke(reg, s.tool, s.args, prefix);
        if (res.declined) return out + "declined by the user. The remaining steps were not run.";
        out += clip(res.result, 200);
        // A taught step that failed leaves the screen in a state the following clicks and typing were not recorded for.
        if (s.tool == "ui_step" && res.result.rfind("Error", 0) == 0) return out + "\nThe remaining steps were not run.";
    }
    return out;
}

std::string prompt_section() {
    std::string names;
    for (auto& r : load()) names += "- " + r.name + (r.description.empty() ? "" : ": " + r.description) + "\n";
    if (names.empty()) return {};
    return "The user's saved routines. When a request names one, call run_routine.\n" + names;
}

std::vector<Routine> due(const std::vector<Routine>& all, const std::string& hhmm, const std::string& day,
                         const std::set<std::string>& running, TriggerState& state) {
    std::vector<Routine> out;
    for (auto& r : all) {
        bool fire = false;
        if (!r.at.empty() && r.at == hhmm) {
            std::string& last = state.fired_on[r.name + "|" + r.at];
            if (last != day) { last = day; fire = true; }
        }
        if (!r.app.empty()) {
            // Linux truncates process names to 15 characters.
            bool now = running.count(r.app) || (r.app.size() > 15 && running.count(r.app.substr(0, 15)));
            auto [it, first] = state.app_running.try_emplace(r.name + "|" + r.app, now);
            if (!first) {
                fire = fire || (now && !it->second);
                it->second = now;
            }
        }
        if (fire) out.push_back(r);
    }
    return out;
}

}  // namespace vc::routines
