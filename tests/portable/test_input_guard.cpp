// type_text / press_hotkey guard: what asks, what is refused, and the wrapper around the platform tools.
#include <string>

#include "test.h"
#include "tools/input_guard.h"

using namespace vc::tools;
using app::InputContext;
using app::InputVerdict;

namespace {
InputContext ctx(const char* process, const char* role = "", const char* name = "", const char* dialog = "") {
    InputContext c;
    c.window = 1;
    c.process = process;
    c.role = role;
    c.name = name;
    c.dialog_text = dialog;
    return c;
}
bool allow(const InputContext& c, const char* keys) { return app::judge_hotkey(c, keys) == InputVerdict::Allow; }
bool ask(const InputContext& c, const char* keys) { return app::judge_hotkey(c, keys) == InputVerdict::Confirm; }
bool refuse(const InputContext& c, const char* keys) { return app::judge_hotkey(c, keys) == InputVerdict::Refuse; }
}  // namespace

TEST(input_guard_everyday_use_is_not_interrupted) {
    InputContext doc = ctx("winword.exe", "document");
    for (const char* k : {"ctrl+c", "ctrl+v", "ctrl+s", "enter", "shift+enter", "delete", "backspace", "alt+tab", "win+d"})
        CHECK(allow(doc, k));
    CHECK(app::judge_text(doc, "Dear Sam,\nplease delete the old one.") == InputVerdict::Allow);
    CHECK(app::judge_text(ctx("chat.exe", "textbox", "Message"), "hello there") == InputVerdict::Allow);
    CHECK(allow(ctx("chrome.exe", "textbox", "Address and search bar"), "enter"));
    CHECK(allow(ctx("explorer.exe", "item", "Holiday photos"), "enter"));
    CHECK(allow(ctx("player.exe", "element"), "space"));
    CHECK(allow(ctx("cmd.exe", "document"), "ctrl+c"));
}

TEST(input_guard_terminals) {
    InputContext term = ctx("WindowsTerminal.exe", "document");
    for (const char* k : {"enter", "Return", "ctrl+v", "shift+insert", "ctrl+m", "y", "space"}) CHECK(ask(term, k));
    for (const char* k : {"up", "tab", "escape", "delete", "ctrl+c", "ctrl+shift+c"}) CHECK(allow(term, k));
    CHECK(app::judge_text(term, "dir") == InputVerdict::Confirm);
    CHECK(app::judge_text(ctx("gnome-terminal-"), "ls") == InputVerdict::Confirm);
    CHECK(ask(ctx("code.exe", "textbox", "Terminal 1, pwsh"), "ctrl+v"));
}

TEST(input_guard_risky_keys) {
    CHECK(ask(ctx("explorer.exe", "item", "report"), "delete"));
    CHECK(ask(ctx("explorer.exe", "item", "report"), "shift+del"));
    CHECK(ask(ctx("explorer.exe", "item", "report"), "ctrl+d"));
    CHECK(ask(ctx("app", ""), "delete"));
    CHECK(ask(ctx("chrome.exe", "document"), "ctrl+shift+delete"));
    CHECK(ask(ctx("outlook.exe", "document"), "ctrl+enter"));
    CHECK(ask(ctx("chat.exe", "textbox", "Message #general"), "enter"));
    CHECK(ask(ctx("app", ""), "enter"));
    CHECK(ask(ctx("mail.exe", "button", "Send"), "enter"));
    CHECK(ask(ctx("mail.exe", "button", "Send"), "space"));
    CHECK(allow(ctx("app.exe", "button", "Next"), "enter"));
    InputContext box = ctx("explorer.exe", "button", "Yes", "Delete File\nAre you sure?");
    CHECK(ask(box, "enter"));
    CHECK(ask(box, "y"));
    CHECK(ask(box, "alt+y"));
    CHECK(app::judge_text(box, "y") == InputVerdict::Confirm);
    CHECK(app::judge_text(ctx("app.exe", "textbox", "Name"), "a\r") == InputVerdict::Confirm);
    CHECK(app::judge_text(ctx("app.exe", "textbox", "Name"), "a\t ") == InputVerdict::Confirm);
}

TEST(input_guard_password_and_own_windows) {
    InputContext pw = ctx("chrome.exe", "textbox", "Password");
    pw.password = true;
    CHECK(app::judge_text(pw, "x") == InputVerdict::Refuse);
    for (const char* k : {"a", "shift+a", "space", "ctrl+v", "shift+insert"}) CHECK(refuse(pw, k));
    CHECK(allow(pw, "tab"));
    CHECK(ask(pw, "enter"));
    InputContext own = ctx("VoiceController.exe", "button");
    own.own_window = true;
    CHECK(refuse(own, "enter"));
}

TEST(input_guard_wraps_the_tool) {
    InputContext front = ctx("app.exe", "document");
    int ran = 0;
    Tool raw{"press_hotkey", "", schema_object(json::object()), Tier::Safe,
             [&](const json&) { ++ran; return std::string("ok"); }, nullptr};
    Registry r;
    r.add(guard_input(std::move(raw), "keys", false, {[&] { return front; }, nullptr}));
    CHECK(r.find("press_hotkey")->tier == Tier::Confirm);
    int prompts = 0;
    bool answer = false;
    ScopedCall call({"", [&](const std::string&) { ++prompts; return answer; }, {}, nullptr});
    auto press = [&](const char* k) { return invoke(r, "press_hotkey", {{"keys", k}}); };

    CHECK(press("ctrl+c").result == "ok" && prompts == 0);
    front = ctx("cmd.exe", "document");
    CHECK(press("enter").declined && prompts == 1 && ran == 1);
    answer = true;
    CHECK(press("enter").result == "ok" && prompts == 2 && ran == 2);
    front.password = true;
    CHECK(press("a").result.find("password") != std::string::npos && ran == 2);

    // The focus moving while the user is asked stops the key press.
    front = ctx("cmd.exe", "document");
    ScopedCall moving({"", [&](const std::string&) { front.window = 2; return true; }, {}, nullptr});
    CHECK(press("enter").result.find("focus changed") != std::string::npos && ran == 2);
}

TEST(input_guard_direct_calls_only_refuse_passwords) {  // dictation calls run() without a tool call around it
    InputContext front = ctx("cmd.exe", "document");
    int ran = 0;
    Tool raw{"type_text", "", schema_object(json::object()), Tier::Safe,
             [&](const json&) { ++ran; return std::string("ok"); }, nullptr};
    Tool t = guard_input(std::move(raw), "text", true, {[&] { return front; }, nullptr});
    CHECK(t.run({{"text", "dir\n"}}) == "ok");
    front.password = true;
    CHECK(t.run({{"text", "x"}}).rfind("Error", 0) == 0 && ran == 1);
}
