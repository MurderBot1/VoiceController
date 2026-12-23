// The macOS/Linux desktop tools over a fake desktop: nothing here touches real windows, keys or the mouse.
#include <algorithm>
#include <filesystem>
#include <memory>

#include "posix/desktop.h"
#include "posix/teach_unix.h"
#include "test.h"
#include "tools/registry.h"
#include "util.h"
#ifdef __linux__
#include "linux/desktop_x11.h"
#endif

using namespace vc;
using namespace vc::tools;

namespace {

struct Fake : desk::Desktop {
    std::vector<desk::Window> ws;
    std::vector<desk::Element> els;
    std::vector<desk::Monitor> ms;
    desk::Element focus;
    std::uint64_t front_window = 1;
    desk::Box placed;
    std::string typed, pressed;
    int presses = 0;

    Fake() {
        desk::Window a;
        a.id = 1;
        a.pid = 100;
        a.process = "gedit";
        a.title = "notes.txt - gedit";
        a.frame = {100, 100, 800, 600};
        desk::Window b = a;
        b.id = 2;
        b.pid = 200;
        b.process = "firefox";
        b.title = "Start - Firefox";
        desk::Window mine = a;
        mine.id = 3;
        mine.title = "VoiceController";
        mine.own = true;
        ws = {a, b, mine};
        ms = {{{0, 0, 1920, 1080}, {0, 30, 1920, 1050}, true}};
    }

    std::vector<desk::Window> windows(std::string*) override { return ws; }
    bool front(desk::Window* out) override {
        for (auto& w : ws)
            if (w.id == front_window) {
                *out = w;
                return true;
            }
        return false;
    }
    bool activate(const desk::Window& w, std::string*) override {
        front_window = w.id;
        return true;
    }
    bool minimize(const desk::Window&, std::string*) override { return true; }
    bool maximize(const desk::Window&, std::string*) override { return true; }
    bool restore(const desk::Window&, std::string*) override { return true; }
    bool close(const desk::Window&, std::string*) override { return true; }
    bool place(const desk::Window&, const desk::Box& frame, std::string*) override {
        placed = frame;
        return true;
    }
    std::vector<desk::Monitor> monitors() override { return ms; }
    bool launch(const std::string& name) override { return name == "gedit"; }
    bool accessibility(std::string*) override { return true; }
    std::vector<desk::Element> elements(const desk::Window&) override { return els; }
    std::string static_text(const desk::Window&, size_t) override { return "Hello"; }
    bool focused(desk::Element* out) override {
        *out = focus;
        return true;
    }
    bool element_at(int, int, desk::Element*, desk::Window*) override { return false; }
    std::string value(const desk::Element&) override { return ""; }
    bool alive(const desk::Element&) override { return true; }
    bool press(const desk::Element&) override {
        ++presses;
        return true;
    }
    bool focus_element(const desk::Element& e) override {
        focus = e;
        return true;
    }
    bool owns_point(const desk::Window&, int, int) override { return true; }
    bool click(int, int, desk::MouseButton, int, std::string*) override { return true; }
    bool drag(int, int, int, int, const desk::StillOk&, std::string*) override { return true; }
    std::string key(const tools::uniximpl::Hotkey& h) override {
        pressed = h.key;
        return "";
    }
    std::string type(const std::string& s, const desk::StillOk& ok) override {
        if (!ok()) return "stopped typing";
        typed += s;
        return "";
    }
    std::string scroll(const tools::uniximpl::ScrollSpec&) override { return ""; }
};

desk::Element element(const char* role, const char* name, bool password = false) {
    desk::Element e;
    e.role = role;
    e.name = name;
    e.password = password;
    e.has_rect = true;
    static int y = 0;
    e.rect = {10, y += 30, 100, 20};
    return e;
}

struct Fixture {
    Fake fake;
    Registry r;
    Fixture() {
        desk::set_desktop_for_tests(&fake);
        register_desktop_app_tools(r);
        register_desktop_input_tools(r);
        register_desktop_layout_tools(r);
        register_desktop_control_tools(r);
        register_desktop_teach_tools(r);
    }
    ~Fixture() { desk::set_desktop_for_tests(nullptr); }
    std::string run(const char* name, const json& a = json::object()) { return r.find(name)->run(a); }
};

bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

}  // namespace

TEST(desk_tools_match_the_windows_names_and_tiers) {
    Fixture f;
    for (const char* n : {"open_app", "list_windows", "focus_window", "window_action", "close_app", "type_text", "press_hotkey",
                          "scroll", "list_monitors", "move_window", "save_layout", "apply_layout", "list_layouts",
                          "delete_layout", "app_snapshot", "app_click", "app_drag", "app_type", "app_get_text",
                          "wait_for_window", "ui_step", "start_watching", "stop_watching"})
        CHECK(f.r.find(n) != nullptr);
    CHECK(f.r.find("delete_layout")->tier == Tier::Confirm);
    CHECK(f.r.find("app_click")->tier == Tier::Confirm);
    CHECK(f.r.find("close_app")->tier == Tier::Moderate);
}

TEST(desk_windows_are_listed_without_our_own) {
    Fixture f;
    std::string out = f.run("list_windows");
    CHECK(has(out, "notes.txt - gedit") && has(out, "[firefox]") && !has(out, "VoiceController"));
    CHECK(has(f.run("focus_window", {{"title", "firefox"}}), "Focused"));
    CHECK(f.fake.front_window == 2);
    CHECK(has(f.run("open_app", {{"name", "gedit"}}), "Opened"));
    CHECK(has(f.run("open_app", {{"name", "-x"}}), "Error"));
    CHECK(has(f.run("wait_for_window", {{"window", "gedit"}, {"timeout_seconds", 1}}), "is open"));
}

TEST(desk_snap_uses_half_of_the_work_area) {
    Fixture f;
    CHECK(has(f.run("window_action", {{"action", "snap_right"}}), "Done"));
    CHECK(f.fake.placed.x == 960 && f.fake.placed.y == 30 && f.fake.placed.w == 960 && f.fake.placed.h == 1050);
}

TEST(desk_password_fields_are_never_typed_into) {
    Fixture f;
    f.fake.els = {element("textbox", "Password", true), element("button", "Delete"), element("button", "Bold")};
    std::string snap = f.run("app_snapshot");
    CHECK(has(snap, "[1] textbox \"Password\"") && has(snap, "password field"));
    CHECK(has(f.run("app_type", {{"id", 1}, {"value", "secret"}}), "password"));
    f.fake.focus = f.fake.els[0];
    CHECK(has(f.run("app_type", {{"value", "secret"}}), "password"));
    CHECK(has(f.run("type_text", {{"text", "secret"}}), "password"));
    CHECK(has(f.run("app_get_text", {{"id", 1}}), "never read"));
    CHECK(f.fake.typed.empty());
}

TEST(desk_risky_clicks_ask_first) {
    Fixture f;
    f.fake.els = {element("button", "Delete"), element("button", "Bold")};
    f.run("app_snapshot");
    const Tool* click = f.r.find("app_click");
    CHECK(!click->auto_approve({{"id", 1}}));
    f.run("app_click", {{"id", 1}});  // consumes the check
    CHECK(click->auto_approve({{"id", 2}}));
    CHECK(has(f.run("app_click", {{"id", 2}}), "Clicked button 'Bold'"));
    // A window that came to the front afterwards is not acted on.
    f.fake.front_window = 2;
    CHECK(has(f.run("app_click", {{"id", 2}}), "Error"));
}

TEST(desk_layouts_round_trip) {
    Fixture f;
    auto path = std::filesystem::temp_directory_path() / "vc_desk_layouts_test.json";
    std::filesystem::remove(path);
    deskimpl::set_layout_path_for_tests(path.string());
    CHECK(has(f.run("save_layout", {{"name", "coding"}}), "2 window(s)"));
    CHECK(has(f.run("list_layouts"), "coding: gedit firefox"));
    f.fake.placed = {};
    CHECK(has(f.run("apply_layout", {{"name", "Coding"}}), "Arranged 2 of 2"));
    CHECK(f.fake.placed.w == 800 && f.fake.placed.h == 600);
    CHECK(has(f.run("delete_layout", {{"name", "coding"}}), "Deleted"));
    CHECK(has(f.run("list_layouts"), "no saved layouts"));
    deskimpl::set_layout_path_for_tests("");
    std::filesystem::remove(path);
}

TEST(desk_key_classification_matches_the_windows_hook) {
    desk::InputEvent e{};
    CHECK(desk::classify_key("a", true, true, false, false, true, false, "win", &e) && e.kind == desk::InputEvent::TypingDown &&
          e.keys.empty());
    CHECK(desk::classify_key("s", true, true, true, false, false, false, "win", &e) && e.keys == "ctrl+s");
    CHECK(desk::classify_key("enter", false, true, false, false, false, false, "win", &e) && e.kind == desk::InputEvent::Enter);
    CHECK(desk::classify_key("d", true, true, false, false, false, true, "cmd", &e) && e.keys == "cmd+d");
    CHECK(!desk::classify_key("tab", false, true, false, true, false, false, "win", &e));
    CHECK(!desk::classify_key("left", false, true, false, false, false, false, "win", &e));
    CHECK(!desk::classify_key("c", true, false, true, false, false, false, "win", &e));
    CHECK(desk::is_editor_process("gedit") && !desk::is_editor_process("slack") && !desk::is_editor_process("electron"));
}

TEST(desk_mac_editing_shortcuts_are_understood) {
    using teach::unix_rec::session_keys;
    CHECK(session_keys("cmd+v", "textbox", true) == "ctrl+v");
    CHECK(session_keys("cmd+s", "textbox", true) == "cmd+s");
    CHECK(session_keys("cmd+v", "textbox", false) == "cmd+v");
}

#ifdef __linux__
TEST(desk_work_area_leaves_out_panels) {
    desk::x11::Strut top;
    top.top = 30;
    top.top_x0 = 0;
    top.top_x1 = 1919;
    desk::Box first = desk::x11::work_area({0, 0, 1920, 1080}, 3840, 1080, {top});
    desk::Box second = desk::x11::work_area({1920, 0, 1920, 1080}, 3840, 1080, {top});
    CHECK(first.y == 30 && first.h == 1050);
    CHECK(second.y == 0 && second.h == 1080);
}
#endif
