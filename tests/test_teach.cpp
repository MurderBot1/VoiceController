// Teach by doing: turning observed actions into routine steps, using made-up events only (nothing is recorded here).
#include <filesystem>

#include "agent/routines.h"
#include "agent/teach.h"
#include "test.h"
#include "tools/invoke.h"

using namespace vc;
using teach::Click;
using teach::Session;
using teach::Target;
using vc::tools::json;

namespace {
Target control(const char* role, const char* name, const char* app = "editor.exe") {
    Target t;
    t.app = app;
    t.window = "Untitled";
    t.window_class = "EditorClass";
    t.role = role;
    t.name = name;
    return t;
}
std::string arg(const Session& s, size_t i, const char* k) {
    return i < s.steps().size() && s.steps()[i].args.contains(k) ? s.steps()[i].args[k].get<std::string>() : std::string();
}
// Everything a session would ever hand on.
std::string everything(const Session& s) {
    std::string out = teach::review_text(s);
    for (auto& st : s.steps()) out += st.tool + st.args.dump();
    return out;
}
}  // namespace

TEST(teach_typed_segment) {
    CHECK(teach::typed_segment("", "hello").text == "hello");
    CHECK(teach::typed_segment("Dear , bye", "Dear Sam, bye").text == "Sam");  // only what was added
    CHECK(teach::typed_segment("secret plans", "secret plans and more").text == " and more");
    CHECK(teach::typed_segment("abc", "ab").text.empty());
    auto t = teach::typed_segment("old", "new");
    CHECK(t.replaced && t.text == "new");
    CHECK(!teach::typed_segment("", "new").replaced);
    CHECK(teach::typed_segment("\xC3\xA9", "\xC3\xA8").text == "\xC3\xA8");  // never splits a character
}

TEST(teach_clicks_and_typing_become_steps) {
    Session s;
    s.click(control("button", "New"), Click::Left);
    Target box = control("textbox", "Title");
    s.focus(box, "");
    s.typing(box, "Hel");
    s.typing(box, "Hello");
    s.focus(box, "Hello, autocompleted");  // an idle look while typing does not move the reference
    s.enter(box);
    s.click(control("button", "Save"), Click::Right);
    CHECK(s.steps().size() == 3);
    CHECK(arg(s, 0, "action") == "click" && arg(s, 0, "name") == "New" && arg(s, 0, "app") == "editor.exe");
    CHECK(arg(s, 1, "action") == "type" && arg(s, 1, "value") == "Hello" && arg(s, 1, "submit") == "true");
    CHECK(arg(s, 2, "action") == "right");
    for (auto& st : s.steps()) CHECK(st.tool == "ui_step");
    CHECK(teach::describe_step(s.steps()[1].args) == "Type \"Hello\" into textbox \"Title\" in editor, then press Enter");
}

TEST(teach_existing_text_is_not_recorded) {
    Session s;
    Target doc = control("document", "Body");
    s.focus(doc, "private diary. ");
    s.typing(doc, "private diary. hi");
    s.flush();
    CHECK(arg(s, 0, "value") == "hi");
    CHECK(everything(s).find("diary") == std::string::npos);

    Session unseen;  // typed before the field could be read: its old content must not be recorded either
    unseen.typing(doc, "private diary. h");
    unseen.typing(doc, "private diary. hi");
    unseen.flush();
    CHECK(everything(unseen).find("diary") == std::string::npos);
    CHECK(arg(unseen, 0, "value") == "i");
}

TEST(teach_password_fields_are_never_recorded) {
    Session s;
    Target pw = control("textbox", "Password");
    pw.password = true;
    s.focus(pw, "hunter2");
    CHECK(s.notes().empty());  // only looking at it is not worth a note
    s.typing(pw, "hunter2x");
    s.paste();
    s.enter(pw);
    s.click(pw, Click::Left);
    s.shortcut(pw, "ctrl+a");
    s.flush();
    CHECK(s.steps().empty());
    CHECK(everything(s).find("hunter2") == std::string::npos);
    CHECK(!s.notes().empty());

    Target blocked = control("button", "Yes");
    blocked.blocked = true;
    s.click(blocked, Click::Left);
    CHECK(s.steps().empty());
}

TEST(teach_paste_secrets_and_terminals_are_left_out) {
    Session s;
    Target box = control("textbox", "Note");
    s.focus(box, "");
    s.shortcut(box, "ctrl+v");
    s.typing(box, "from the clipboard");
    s.flush();
    CHECK(s.steps().empty());

    s.focus(box, "");
    s.typing(box, "my password is hunter2hunter2");
    s.flush();
    CHECK(s.steps().empty());

    Target term = control("document", "Text Area", "WindowsTerminal.exe");
    s.focus(term, "C:\\>");
    s.typing(term, "C:\\>dir");
    s.flush();
    CHECK(s.steps().empty());
    CHECK(s.notes().size() == 3);
}

TEST(teach_shortcuts_double_clicks_menus_and_limit) {
    Session s;
    Target file = control("item", "report.txt", "explorer.exe");
    s.click(file, Click::Left);
    s.click(file, Click::Double);
    CHECK(s.steps().size() == 1 && arg(s, 0, "action") == "double");

    Target box = control("textbox", "Search");
    s.shortcut(box, "ctrl+a");  // part of editing, not a step
    CHECK(s.steps().size() == 1);
    s.shortcut(box, "ctrl+s");
    CHECK(arg(s, 1, "keys") == "ctrl+s" && arg(s, 1, "name").empty());

    Target popup = control("menuitem", "Save as", "other.exe");
    popup.popup = true;
    s.click(popup, Click::Left);
    CHECK(arg(s, 2, "app") == "editor.exe");  // searched in the window that opened the menu

    s.click(control("button", ""), Click::Left);
    CHECK(s.steps().size() == 3);
    for (int i = 0; i < 30; ++i) s.click(control("button", "Next"), Click::Left);
    CHECK(s.full() && s.steps().size() == routines::kMaxSteps);
}

TEST(teach_replay_approval_rules) {
    CHECK(!teach::key_needs_approval("ctrl+s", "", "", "editor.exe"));
    CHECK(!teach::key_needs_approval("enter", "textbox", "Search", "editor.exe"));
    CHECK(teach::key_needs_approval("enter", "textbox", "Message", "chat.exe"));
    CHECK(teach::key_needs_approval("alt+f4", "", "", "editor.exe"));
    CHECK(teach::key_needs_approval("ctrl+enter", "", "", "mail.exe"));
    CHECK(teach::key_needs_approval("ctrl+s", "", "", "cmd.exe"));
}

TEST(teach_saved_steps_replay_through_the_gate_and_stop_on_failure) {
    tools::Registry reg;
    int ran = 0;
    tools::Tool t;
    t.name = "ui_step";
    t.description = "fake";
    t.parameters = tools::schema_object(json::object(), {"action", "app"});
    t.tier = tools::Tier::Confirm;
    t.run = [&ran](const json& a) {
        ++ran;
        return a.value("name", "") == "Gone" ? std::string("Error: cannot find it") : std::string("Clicked");
    };
    reg.add(std::move(t));

    Session s;
    s.click(control("button", "Gone"), Click::Left);
    s.click(control("button", "Next"), Click::Left);
    json steps = json::array();
    for (auto& st : s.steps()) steps.push_back({{"tool", st.tool}, {"args", st.args}});
    routines::Routine r;
    std::string err;
    CHECK(routines::parse({{"name", "morning"}, {"steps", steps}}, reg, r, &err));
    CHECK(!routines::allowed_unattended(reg, "ui_step"));
    CHECK(!routines::parse({{"name", "x"}, {"steps", json::array({{{"tool", "start_watching"}}})}}, reg, r, &err));

    CHECK(routines::run(reg, r, false).find("declined") != std::string::npos);  // nobody to ask
    CHECK(ran == 0);
    tools::ScopedCall scope({"run morning", [](const std::string&) { return true; }, {}, nullptr});
    CHECK(routines::run(reg, r, false).find("remaining steps were not run") != std::string::npos);
    CHECK(ran == 1);
}
