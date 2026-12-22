#include <cstdlib>

#include "app/config.h"
#include "core/stop_command.h"
#include "test.h"
#include "tools/app_logic.h"
#include "tools/builtin.h"
#include "tools/cancel.h"

using namespace vc;
namespace app = vc::tools::app;

TEST(app_risky_labels) {
    for (const char* l : {"Delete", "&Delete file", "Send", "Install now", "Shut down", "Empty Recycle Bin", "Don't Save", "Pay $5", "Run"})
        CHECK(app::is_risky_label(l));
    for (const char* l : {"Open", "Save", "Cancel", "Sender name", "Runtime", "Postpone", "Display", "", "File"})
        CHECK(!app::is_risky_label(l));
    CHECK(app::click_needs_approval("Yes", "Are you sure you want to delete report.txt?"));
    CHECK(app::click_needs_approval("&OK", "Send this message now?"));
    CHECK(!app::click_needs_approval("OK", "Settings saved."));
    CHECK(!app::click_needs_approval("Cancel", "Delete everything?"));
}

TEST(app_typing_approval) {
    app::TypeRequest r;
    r.role = "textbox";
    r.name = "Message";
    r.process = "chat.exe";
    r.text = "hello";
    CHECK(!app::type_needs_approval(r));
    r.submit = true;
    CHECK(app::type_needs_approval(r));
    r.name = "Search";
    CHECK(!app::type_needs_approval(r));
    r.submit = false;
    r.name = "Message";
    r.text = "a\nb";
    CHECK(app::type_needs_approval(r));
    r.role = "document";
    CHECK(!app::type_needs_approval(r));
    r.clear = true;
    CHECK(app::type_needs_approval(r));
    r = {};
    r.process = "WindowsTerminal.exe";
    r.text = "dir";
    CHECK(app::type_needs_approval(r));
}

TEST(app_pick_element) {
    std::vector<std::string> names = {"Save as", "Save", "Open"};
    std::string err;
    int matches = 0;
    CHECK(app::pick_element(names, 3, "", &err, &matches) == 2);
    CHECK(app::pick_element(names, 0, "save", &err, &matches) == 1);  // exact beats the earlier partial match
    CHECK(matches == 2);
    CHECK(app::pick_element(names, 4, "", &err, &matches) == -1);
    CHECK(app::pick_element(names, -1, "", &err, &matches) == -1);
    CHECK(app::pick_element(names, 0, "quit", &err, &matches) == -1);
    CHECK(app::pick_element({}, 1, "", &err, &matches) == -1);
}

TEST(app_stop_command) {
    using core::is_stop_command;
    for (const char* t : {"Stop.", "stop it!", "Please stop", "Okay, stop.", "Cancel that.", "Never mind.", "Stop, stop."})
        CHECK(is_stop_command(t));
    for (const char* t : {"stop the music", "cancel my 3pm meeting", "don't stop", "open stopwatch", ""})
        CHECK(!is_stop_command(t));
}

TEST(app_tools_cancel_and_guards) {
    tools::Registry r;
    tools::register_builtin_tools(r);
    std::atomic<bool> cancel{true};
    {
        tools::CancelScope scope(&cancel);
        CHECK(tools::cancel_requested());
        std::string out = r.find("wait_for_window")->run({{"window", "vc-no-such-window-zz"}, {"timeout_seconds", 30}});
        CHECK(out.find("stopped") != std::string::npos);
    }
    CHECK(!tools::cancel_requested());
    for (const char* n : {"app_click", "app_type", "app_drag"}) {
        CHECK(r.find(n)->tier == tools::Tier::Confirm);
        CHECK((bool)r.find(n)->auto_approve);
    }
    // Without a snapshot there is nothing to click.
    CHECK(r.find("app_click")->run({{"id", 1}}).rfind("Error:", 0) == 0);
}
