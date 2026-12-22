// Live UI Automation check, skipped unless VC_LIVE_UI_TEST=<title of a scratch window> (see tests/live/scratch_window.ps1).
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "test.h"
#include <windows.h>

#include "tools/builtin.h"
#include "tools/invoke.h"
#include "util.h"

using namespace vc;

TEST(app_control_live) {
    const char* title = std::getenv("VC_LIVE_UI_TEST");
    if (!title) return;
    tools::Registry r;
    tools::register_builtin_tools(r);
    // The PC may be in use: once another window takes the focus, make no further calls (app_snapshot and
    // app_get_text without `window` would read it, and print what they read).
    bool lost = false;
    auto ours_in_front = [&] {
        wchar_t text[256] = {};
        GetWindowTextW(GetForegroundWindow(), text, 256);
        return narrow(text) == title;
    };
    auto call = [&](const char* tool, const nlohmann::json& args) {
        bool brings_front = std::string(tool) == "wait_for_window" || args.contains("window");
        if (!brings_front && (lost || !ours_in_front())) {
            if (!lost) std::printf("  [stopped] the scratch window is no longer in front; rerun with the PC idle\n");
            lost = true;
            return std::string("skipped");
        }
        const tools::Tool* t = r.find(tool);
        bool approved = !t->auto_approve || t->auto_approve(args);
        if (!approved) std::printf("  [would ask] %s\n", t->describe(args).c_str());
        std::string out = t->run(args);
        std::printf("> %s %s%s\n%s\n", tool, args.dump().c_str(), approved ? "" : " (approved)", out.c_str());
        return out;
    };
    // Abort unless the scratch window is really the target: nothing else may be touched.
    bool found = call("wait_for_window", {{"window", title}}).find("is open") != std::string::npos;
    CHECK(found);
    if (!found) return;
    std::string first = call("app_snapshot", {{"window", title}});
    bool ours = first.rfind("Window: \"" + std::string(title) + "\"", 0) == 0 && first.find("Press me") != std::string::npos;
    CHECK(ours);
    if (!ours) return;
    CHECK(call("app_click", {{"text", "Press me"}}).find("Clicked") == 0);
    CHECK(call("app_click", {{"text", "Agree"}}).find("Clicked") == 0);
    CHECK(call("app_type", {{"target", "Notes"}, {"value", "hello from vc"}}).find("Typed") == 0);
    CHECK(call("app_type", {{"target", "Secret"}, {"value", "nope"}}).find("password") != std::string::npos);
    call("app_get_text", {{"id", 4}});  // textbox "Notes"
    CHECK(call("app_get_text", {}).find("hello from vc") != std::string::npos);
    CHECK(call("app_get_text", {}).find("clicked=1 agree=True") != std::string::npos);
    call("app_click", {{"text", "Delete file"}});  // must be reported as needing approval
    CHECK(call("app_click", {{"text", "Actions"}}).find("Clicked") == 0);
    CHECK(call("app_snapshot", {{"filter", "menuitem"}}).find("Say hi") != std::string::npos);
    CHECK(call("app_click", {{"text", "Say hi"}}).find("Clicked") == 0);
    CHECK(call("app_snapshot", {}).find("Gamma") != std::string::npos);
    CHECK(call("app_click", {{"text", "Beta"}}).find("Clicked") == 0);
    CHECK(call("app_click", {{"text", "Second tab"}}).find("Clicked") == 0);
    CHECK(call("app_snapshot", {}).find("On page two") != std::string::npos);
    CHECK(call("app_click", {{"text", "On page two"}, {"action", "right"}}).find("Right-clicked") == 0);
    CHECK(call("app_click", {{"x", 1}, {"y", 1}}).find("Error") == 0);  // outside the scratch window
}

// The same scratch window for the blind keyboard tools: the guard has to read the real focused control.
TEST(keyboard_guard_live) {
    const char* title = std::getenv("VC_LIVE_UI_TEST");
    if (!title) return;
    tools::Registry r;
    tools::register_builtin_tools(r);
    int asked = 0;
    tools::ScopedCall scope({"", [&](const std::string& what) { ++asked; std::printf("  [asked] %s\n", what.c_str()); return false; },
                             {}, nullptr});
    auto ours = [&] {
        char now[256] = {};
        GetWindowTextA(GetForegroundWindow(), now, sizeof(now));
        return std::string(now) == title;
    };
    auto call = [&](const char* tool, const nlohmann::json& args) -> std::string {
        if (!ours()) return "(scratch window not in front: skipped)";  // never type anywhere else
        std::string out = tools::invoke(r, tool, args).result;
        std::printf("> %s %s\n%s\n", tool, args.dump().c_str(), out.c_str());
        return out;
    };
    tools::invoke(r, "app_snapshot", {{"window", title}});
    CHECK(ours());
    if (!ours()) return;
    call("app_click", {{"text", "Notes"}});
    CHECK(call("type_text", {{"text", "typed blind"}}).find("Typed") == 0 && asked == 0);
    Sleep(300);
    CHECK(call("app_get_text", {}).find("typed blind") != std::string::npos);
    CHECK(call("press_hotkey", {{"keys", "ctrl+a"}}).find("Pressed") == 0 && asked == 0);
    call("press_hotkey", {{"keys", "enter"}});  // a text box that is not a search box
    CHECK(asked == 1);
    call("app_click", {{"text", "Secret"}});
    CHECK(call("type_text", {{"text", "nope"}}).find("password") != std::string::npos);
    CHECK(call("press_hotkey", {{"keys", "ctrl+v"}}).find("password") != std::string::npos);
    CHECK(call("press_hotkey", {{"keys", "tab"}}).find("Pressed") == 0 && asked == 1);
    call("app_click", {{"text", "Beta"}});
    call("press_hotkey", {{"keys", "delete"}});
    CHECK(asked == 2);
}
