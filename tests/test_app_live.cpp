// Live UI Automation check, skipped unless VC_LIVE_UI_TEST=<title of a scratch window> (see tests/live/scratch_window.ps1).
#include <cstdio>
#include <cstdlib>
#include <string>

#include "test.h"
#include "tools/builtin.h"

using namespace vc;

TEST(app_control_live) {
    const char* title = std::getenv("VC_LIVE_UI_TEST");
    if (!title) return;
    tools::Registry r;
    tools::register_builtin_tools(r);
    auto call = [&](const char* tool, const nlohmann::json& args) {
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
