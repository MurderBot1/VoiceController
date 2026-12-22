#include <filesystem>
#include <fstream>

#include "agent/routines.h"
#include "test.h"
#include "tools/builtin.h"
#include "tools/registry.h"
#include "util.h"

using namespace vc;
using vc::tools::json;

static tools::Registry& reg() {
    static tools::Registry r = [] {
        tools::Registry x;
        tools::register_builtin_tools(x);
        return x;
    }();
    return r;
}

static std::string run(const char* tool, const json& args) {
    auto* t = reg().find(tool);
    return t ? t->run(args) : "MISSING TOOL";
}

TEST(registry_has_all_v1_tools_with_valid_schemas) {
    const char* names[] = {"open_app", "list_windows", "focus_window", "window_action", "close_app", "get_volume", "set_volume",
                           "toggle_mute", "media_control", "get_system_stats", "lock_screen", "type_text", "press_hotkey", "scroll",
                           "open_url", "web_search", "get_clipboard", "set_clipboard", "search_files", "read_file", "write_note",
                           "run_powershell", "create_skill", "browser_snapshot", "browser_click", "browser_type", "browser_navigate", "browser_get_text", "browser_tabs", "create_tool", "delete_tool",
                           "set_timer", "list_timers", "cancel_timer", "snooze_timer", "remember", "list_memories", "forget", "save_routine", "list_routines", "run_routine", "delete_routine", "read_screen", "look_at_screen",
                           "app_snapshot", "app_click", "app_drag", "app_type", "app_get_text", "wait_for_window",
                           "list_monitors", "move_window", "save_layout", "apply_layout", "list_layouts", "delete_layout",
                           "register_project", "list_projects", "remove_project", "set_project_command", "open_project", "git_status",
                           "git_log", "git_pull", "ci_status", "run_project_command",
                           "ui_step", "start_watching", "stop_watching",
                           "screenshot", "screen_record", "stop_recording", "open_last_capture"};
    for (auto n : names) {
        auto* t = reg().find(n);
        CHECK(t != nullptr);
        if (!t) continue;
        CHECK(t->parameters["type"] == "object" && t->parameters.contains("properties"));
        CHECK(!t->description.empty() && t->run);
    }
    CHECK(reg().size() == 98);
}

TEST(safety_tiers) {
    CHECK(reg().find("run_powershell")->tier == tools::Tier::Confirm);
    CHECK(reg().find("lock_screen")->tier == tools::Tier::Confirm);
    CHECK(reg().find("close_app")->tier == tools::Tier::Moderate);
    CHECK(reg().find("set_volume")->tier == tools::Tier::Safe);
}

// Unattended routine triggers must not take screenshots or start recordings: they only run Safe tools.
TEST(capture_tools_are_not_safe_tier_and_no_snipping_tool) {
    for (auto n : {"screenshot", "screen_record", "open_last_capture"}) {
        CHECK(reg().find(n)->tier == tools::Tier::Moderate);
        CHECK(!vc::routines::allowed_unattended(reg(), n));
    }
    CHECK(run("open_app", {{"name", "Screenshot"}}).find("use the screenshot") != std::string::npos);
    CHECK(run("open_app", {{"name", "screen recorder"}}).rfind("Error", 0) == 0);
}

TEST(powershell_readonly_allowlist) {
    using tools::is_readonly_powershell;
    CHECK(is_readonly_powershell("Get-Process"));
    CHECK(is_readonly_powershell("Get-ChildItem C:\\Users -Recurse"));
    CHECK(is_readonly_powershell("Get-Process | Sort-Object CPU | Select-Object -First 5"));
    CHECK(!is_readonly_powershell("Remove-Item C:\\x"));
    CHECK(!is_readonly_powershell("Get-Process; Remove-Item C:\\x"));
    CHECK(!is_readonly_powershell("Get-Process | Stop-Process"));
    CHECK(!is_readonly_powershell("Get-Content a > b"));
    CHECK(!is_readonly_powershell("Get-Item $env:USERPROFILE"));
    CHECK(!is_readonly_powershell("Get-Process & calc"));
    CHECK(!is_readonly_powershell("Get-Date `n calc"));
    CHECK(!is_readonly_powershell("iex (Get-Content x)"));
    CHECK(!is_readonly_powershell(""));
}

TEST(open_url_rejects_non_http) {
    CHECK(run("open_url", {{"url", "file:///c:/windows/system32/calc.exe"}}).find("only http") != std::string::npos);
    CHECK(run("open_url", {{"url", "javascript:alert(1)"}}).find("only http") != std::string::npos);
    CHECK(run("open_url", {{"url", ""}}).find("Error") == 0);
}

TEST(press_hotkey_validation) {
    CHECK(run("press_hotkey", {{"keys", "ctrl+bogus"}}).find("unknown key") != std::string::npos);
    CHECK(run("press_hotkey", {{"keys", ""}}).find("Error") == 0);
}

TEST(file_tools_roundtrip) {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / "vc_test_files";
    fs::create_directories(dir);
    fs::path f = dir / "unit_test_note_xyz.txt";
    { std::ofstream o(f); o << "hello from the unit test"; }
    auto found = run("search_files", {{"query", "note_xyz"}, {"folder", dir.string()}});
    CHECK(found.find("unit_test_note_xyz.txt") != std::string::npos);
    CHECK(run("read_file", {{"path", f.string()}}) == "hello from the unit test");
    CHECK(run("read_file", {{"path", (dir / "missing.txt").string()}}).find("not found") != std::string::npos);
    { std::ofstream o(dir / "bin.dat", std::ios::binary); o.put('a'); o.put('\0'); o.put('b'); }
    CHECK(run("read_file", {{"path", (dir / "bin.dat").string()}}).find("binary") != std::string::npos);
    fs::remove_all(dir);
}

TEST(system_stats_and_unknown_args) {
    CHECK(run("get_system_stats", json::object()).find("memory") != std::string::npos);
    CHECK(run("set_volume", json::object()).find("Error") == 0);       // neither level nor delta
    CHECK(run("media_control", {{"action", "explode"}}).find("Unknown") == 0);
}

TEST(summarize_call_format) {
    CHECK(tools::summarize_call("set_volume", {{"level", 30}}) == "set_volume(level=30)");
    CHECK(tools::summarize_call("open_app", {{"name", "notepad"}}) == "open_app(name='notepad')");
}

TEST(registry_list_describes_every_tool) {
    auto infos = reg().list();
    CHECK(infos.size() == reg().size());
    bool saw_confirm = false, saw_safe = false;
    for (auto& i : infos) {
        CHECK(!i.name.empty() && !i.description.empty() && i.source == "builtin");
        CHECK(i.parameters.contains("properties"));
        if (i.tier == tools::Tier::Confirm) saw_confirm = true;
        if (i.tier == tools::Tier::Safe) saw_safe = true;
    }
    CHECK(saw_confirm && saw_safe);
}
