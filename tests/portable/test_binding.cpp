// Portable tests for Binding (platform/hotkey.h) and the push-to-talk binding config migration/round trip.
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

#include "app/config.h"
#include "platform/binding_util.h"
#include "platform/hotkey.h"
#include "test.h"
#include "util.h"

using namespace vc;
using namespace vc::platform;
namespace fs = std::filesystem;

namespace {

Binding parse_ok(const std::string& s) {
    Binding b;
    CHECK(Binding::parse(s, &b));
    return b;
}

void check_roundtrip(const std::string& canonical) {
    Binding b = parse_ok(canonical);
    CHECK(b.valid());
    CHECK(b.to_string() == canonical);
    Binding again = parse_ok(b.to_string());
    CHECK(again == b);
}

struct ConfigSandbox {
    fs::path dir;
    ConfigSandbox() {
        dir = fs::temp_directory_path() / "vc_test_binding_config";
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        set_config_path_for_tests(dir / "config.json");
    }
    ~ConfigSandbox() {
        set_config_path_for_tests({});
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void write_json(const std::string& text) const { CHECK(write_text_file(dir / "config.json", text)); }
    std::string read_json() const {
        std::string t;
        CHECK(read_text_file(dir / "config.json", t));
        return t;
    }
};

}  // namespace

TEST(binding_mouse_roundtrip) {
    for (const char* s : {"mouse:left", "mouse:right", "mouse:middle", "mouse:x1", "mouse:x2"}) check_roundtrip(s);
    Binding b = parse_ok("mouse:x1");
    CHECK(b.kind == Binding::Kind::Mouse && b.mouse_button == 4 && b.modifiers == 0);
    CHECK(parse_ok("mouse:x2").mouse_button == 5);
    CHECK(parse_ok("mouse:middle").mouse_button == 3);

    // case-insensitive + trims + aliases back->x1, forward->x2
    CHECK(parse_ok("  MOUSE:Back ").to_string() == "mouse:x1");
    CHECK(parse_ok("mouse:FORWARD").to_string() == "mouse:x2");
    CHECK(parse_ok("Mouse:Middle").to_string() == "mouse:middle");
}

TEST(binding_key_roundtrip_all_classes) {
    for (const char* s : {"key:a", "key:z", "key:0", "key:9", "key:f1", "key:f12", "key:f13", "key:f24",
                          "key:space", "key:enter", "key:tab", "key:escape", "key:backspace", "key:capslock",
                          "key:left", "key:right", "key:up", "key:down", "key:home", "key:end", "key:pageup",
                          "key:pagedown", "key:insert", "key:delete",
                          "key:leftctrl", "key:rightctrl", "key:leftshift", "key:rightshift", "key:leftalt",
                          "key:rightalt", "key:leftmeta", "key:rightmeta",
                          "key:numpad0", "key:numpad5", "key:numpad9", "key:numpadadd", "key:numpadsubtract",
                          "key:numpadmultiply", "key:numpaddivide", "key:numpaddecimal", "key:numpadenter",
                          "key:minus", "key:equals", "key:comma", "key:period", "key:slash", "key:backslash",
                          "key:semicolon", "key:quote", "key:leftbracket", "key:rightbracket", "key:grave",
                          "key:printscreen", "key:scrolllock", "key:pause", "key:menu"})
        check_roundtrip(s);

    // modifier keys as the key work with modifiers == 0
    Binding b = parse_ok("key:rightalt");
    CHECK(b.kind == Binding::Kind::Key && b.key == "rightalt" && b.modifiers == 0);
    CHECK(parse_ok("key:leftctrl").modifiers == 0);

    // all 26 letters and 10 digits are accepted
    for (char c = 'a'; c <= 'z'; ++c) CHECK(Binding::parse(std::string("key:") + c, nullptr));
    for (char c = '0'; c <= '9'; ++c) CHECK(Binding::parse(std::string("key:") + c, nullptr));
    // all f1..f24 are accepted, f25/f0/f01 are not
    for (int i = 1; i <= 24; ++i) CHECK(Binding::parse("key:f" + std::to_string(i), nullptr));
    CHECK(!Binding::parse("key:f0", nullptr));
    CHECK(!Binding::parse("key:f25", nullptr));
    CHECK(!Binding::parse("key:f01", nullptr));
}

TEST(binding_modifiers_and_aliases) {
    Binding b = parse_ok("key:ctrl+shift+space");
    CHECK(b.modifiers == (kModCtrl | kModShift) && b.key == "space");
    CHECK(b.to_string() == "key:ctrl+shift+space");

    // modifier aliases, any order, canonical output order ctrl+shift+alt+meta
    CHECK(parse_ok("key:control+shift+space").to_string() == "key:ctrl+shift+space");
    CHECK(parse_ok("key:shift+ctrl+a").to_string() == "key:ctrl+shift+a");
    CHECK(parse_ok("key:cmd+a").to_string() == "key:meta+a");
    CHECK(parse_ok("key:win+a").to_string() == "key:meta+a");
    CHECK(parse_ok("key:super+a").to_string() == "key:meta+a");
    CHECK(parse_ok("key:meta+a").to_string() == "key:meta+a");
    CHECK(parse_ok("key: meta + alt + control + shift + DEL ").to_string() == "key:ctrl+shift+alt+meta+delete");
    CHECK(parse_ok("key:alt+f4").to_string() == "key:alt+f4");

    // key aliases
    CHECK(parse_ok("key:esc").to_string() == "key:escape");
    CHECK(parse_ok("key:return").to_string() == "key:enter");
    CHECK(parse_ok("key:del").to_string() == "key:delete");
    CHECK(parse_ok("key:ctrl+esc").to_string() == "key:ctrl+escape");
    CHECK(parse_ok("KEY:Shift+F13").to_string() == "key:shift+f13");
}

TEST(binding_invalid_input) {
    for (const char* s : {"", "   ", "mouse:", "mouse: x3", "mouse:4", "mouse:x0", "mouse:side", "mouse:x1 extra",
                          "key:", "key:foo", "key:ab", "key:a1", "key:ctrl", "key:shift", "key:ctrl+",
                          "key:+a", "key:a++b", "key:ctrl+bogus+a", "key:ctrl+ctrl+a", "key:ctrl+control+a",
                          "key:ctrl+leftctrl", "key:shift+rightalt", "key:back", "key:forward",
                          "f13", "a", "ctrl+a", "x1", "mouse", "key", "-mouse:x1", "mouse:x1|key:a"}) {
        Binding untouched = parse_ok("key:f13");
        CHECK(!Binding::parse(s, &untouched));
        CHECK(untouched.key == "f13" && untouched.kind == Binding::Kind::Key);
    }
    Binding none;
    CHECK(!Binding::parse("bogus", &none));
    CHECK(none.kind == Binding::Kind::None);
    CHECK(!none.valid());
    CHECK(none.to_string().empty());
    CHECK(none.describe().empty());
}

TEST(binding_list_parsing) {
    auto list = Binding::parse_list(" key:a | mouse:x1 | bogus | key:ctrl+shift+space | ");
    CHECK(list.size() == 3);
    if (list.size() == 3) {
        CHECK(list[0].to_string() == "key:a");
        CHECK(list[1].to_string() == "mouse:x1");
        CHECK(list[2].to_string() == "key:ctrl+shift+space");
    }
    CHECK(Binding::list_to_string(list) == "key:a|mouse:x1|key:ctrl+shift+space");

    CHECK(Binding::parse_list("").empty());
    CHECK(Binding::parse_list("||bogus||").empty());
    CHECK(Binding::parse_list("mouse:x1||mouse:x2").size() == 2);

    // duplicates are preserved (the UI flags them)
    CHECK(Binding::parse_list("key:a|key:a").size() == 2);

    // list_to_string skips invalid/None bindings
    std::vector<Binding> with_none{parse_ok("mouse:x2"), Binding{}, parse_ok("key:f13")};
    CHECK(Binding::list_to_string(with_none) == "mouse:x2|key:f13");
    CHECK(Binding::list_to_string({}).empty());
}

TEST(binding_describe_strings) {
    CHECK(parse_ok("mouse:left").describe() == "Left click");
    CHECK(parse_ok("mouse:right").describe() == "Right click");
    CHECK(parse_ok("mouse:middle").describe() == "Middle click");
    CHECK(parse_ok("mouse:x1").describe() == "Mouse 4 (Back)");
    CHECK(parse_ok("mouse:x2").describe() == "Mouse 5 (Forward)");
    CHECK(parse_ok("key:ctrl+shift+space").describe() == "Ctrl+Shift+Space");
    CHECK(parse_ok("key:rightalt").describe() == "Right Alt");
    CHECK(parse_ok("key:leftctrl").describe() == "Left Ctrl");
    CHECK(parse_ok("key:leftshift").describe() == "Left Shift");
    CHECK(parse_ok("key:f13").describe() == "F13");
    CHECK(parse_ok("key:numpad5").describe() == "Numpad 5");
    CHECK(parse_ok("key:a").describe() == "A");
    CHECK(parse_ok("key:7").describe() == "7");
    CHECK(parse_ok("key:space").describe() == "Space");
    CHECK(parse_ok("key:enter").describe() == "Enter");
    CHECK(parse_ok("key:escape").describe() == "Escape");
    CHECK(parse_ok("key:backspace").describe() == "Backspace");
    CHECK(parse_ok("key:capslock").describe() == "Caps Lock");
    CHECK(parse_ok("key:left").describe() == "Left");
    CHECK(parse_ok("key:pageup").describe() == "Page Up");
    CHECK(parse_ok("key:pagedown").describe() == "Page Down");
    CHECK(parse_ok("key:numpadadd").describe() == "Numpad +");
    CHECK(parse_ok("key:numpadenter").describe() == "Numpad Enter");
    CHECK(parse_ok("key:minus").describe() == "-");
    CHECK(parse_ok("key:quote").describe() == "'");
    CHECK(parse_ok("key:printscreen").describe() == "Print Screen");
    CHECK(parse_ok("key:ctrl+a").describe() == "Ctrl+A");
    CHECK(parse_ok("key:alt+f4").describe() == "Alt+F4");

#if defined(__APPLE__)
    const char* meta = "Cmd";
#elif defined(_WIN32)
    const char* meta = "Win";
#else
    const char* meta = "Super";
#endif
    CHECK(parse_ok("key:leftmeta").describe() == std::string("Left ") + meta);
    CHECK(parse_ok("key:rightmeta").describe() == std::string("Right ") + meta);
    CHECK(parse_ok("key:meta+a").describe() == std::string(meta) + "+A");
    CHECK(parse_ok("key:ctrl+shift+alt+meta+space").describe() == std::string("Ctrl+Shift+Alt+") + meta + "+Space");
}

TEST(binding_equality_and_suppress) {
    Binding a = parse_ok("key:ctrl+a");
    Binding b = parse_ok("key:control+a");
    CHECK(a == b);
    b.suppress = false;
    CHECK(a == b);  // suppress is not part of identity or the string form
    CHECK(a.to_string() == b.to_string());
    CHECK(!(a == parse_ok("key:shift+a")));
    CHECK(!(a == parse_ok("key:ctrl+b")));
    CHECK(!(parse_ok("mouse:x1") == parse_ok("mouse:x2")));
    CHECK(!(parse_ok("key:space") == parse_ok("mouse:middle")));
}

TEST(binding_risky_mouse_warning) {
    CHECK(is_risky_mouse(1));
    CHECK(is_risky_mouse(2));
    CHECK(!is_risky_mouse(3));
    CHECK(!is_risky_mouse(4));
    CHECK(!is_risky_mouse(5));
    CHECK(!is_risky_mouse(0));

    CHECK(!binding_warning(parse_ok("mouse:left")).empty());
    CHECK(!binding_warning(parse_ok("mouse:right")).empty());
    CHECK(binding_warning(parse_ok("mouse:middle")).empty());
    CHECK(binding_warning(parse_ok("mouse:x1")).empty());
    CHECK(binding_warning(parse_ok("key:space")).empty());
    CHECK(binding_warning(Binding{}).empty());
}

TEST(config_ptt_legacy_migration) {
    CHECK(Config::migrate_ptt_button("xbutton1") == "mouse:x1");
    CHECK(Config::migrate_ptt_button("xbutton2") == "mouse:x2");
    CHECK(Config::migrate_ptt_button("both") == "mouse:x1|mouse:x2");
    CHECK(Config::migrate_ptt_button(" XButton2 ") == "mouse:x2");
    CHECK(Config::migrate_ptt_button("") == "mouse:x1");
    CHECK(Config::migrate_ptt_button("unknown") == "mouse:x1");

    Config d;
    CHECK(d.ptt_bindings == "mouse:x1");
}

TEST(config_ptt_migration_from_old_json) {
    ConfigSandbox sb;

    // default when nothing is stored
    Config defaults = Config::load();
    CHECK(defaults.ptt_bindings == "mouse:x1");
    CHECK(defaults.suppress_default_action);

    // legacy button only -> migrated
    sb.write_json(R"({"push_to_talk":{"button":"xbutton2","suppress_default_action":false,"min_hold_ms":321}})");
    Config c = Config::load();
    CHECK(c.ptt_bindings == "mouse:x2");
    CHECK(c.ptt_button == "xbutton2");
    CHECK(!c.suppress_default_action);
    CHECK(c.min_hold_ms == 321);

    sb.write_json(R"({"push_to_talk":{"button":"both"}})");
    CHECK(Config::load().ptt_bindings == "mouse:x1|mouse:x2");

    sb.write_json(R"({"push_to_talk":{"button":"xbutton1"}})");
    CHECK(Config::load().ptt_bindings == "mouse:x1");

    // bindings present wins over legacy button
    sb.write_json(R"({"push_to_talk":{"button":"xbutton1","bindings":"key:ctrl+shift+space|mouse:x2"}})");
    Config n = Config::load();
    CHECK(n.ptt_bindings == "key:ctrl+shift+space|mouse:x2");
}

TEST(config_ptt_roundtrip) {
    ConfigSandbox sb;
    Config c;
    c.ptt_bindings = "key:ctrl+shift+space|mouse:x2";
    c.suppress_default_action = false;
    c.min_hold_ms = 123;
    CHECK(c.save());

    auto j = nlohmann::json::parse(sb.read_json());
    CHECK(j["push_to_talk"]["bindings"] == "key:ctrl+shift+space|mouse:x2");
    CHECK(j["push_to_talk"].contains("button"));  // legacy key still written for older builds
    CHECK(j["push_to_talk"]["suppress_default_action"] == false);
    CHECK(j["push_to_talk"]["min_hold_ms"] == 123);

    Config d = Config::load();
    CHECK(d.ptt_bindings == c.ptt_bindings);
    CHECK(d.suppress_default_action == false);
    CHECK(d.min_hold_ms == 123);

    // legacy button mirrors plain x1/x2/both lists
    auto saved_legacy = [&](const std::string& bindings) {
        Config x;
        x.ptt_bindings = bindings;
        CHECK(x.save());
        return nlohmann::json::parse(sb.read_json())["push_to_talk"]["button"].get<std::string>();
    };
    CHECK(saved_legacy("mouse:x1") == "xbutton1");
    CHECK(saved_legacy("mouse:x2") == "xbutton2");
    CHECK(saved_legacy("mouse:x1|mouse:x2") == "both");
    CHECK(saved_legacy("mouse:x2|mouse:x1") == "both");
    CHECK(saved_legacy("mouse:middle") == "xbutton1");

    // saved file parses back as a list of valid bindings
    Config x;
    x.ptt_bindings = "mouse:x1|key:f13";
    CHECK(x.save());
    auto list = Binding::parse_list(Config::load().ptt_bindings);
    CHECK(list.size() == 2 && list[0].to_string() == "mouse:x1" && list[1].to_string() == "key:f13");
}
