// Headless tests for the macOS hotkey listener logic: key-code table round trips, mouse mapping, matcher state machine
// (repeat, modifier-only, chord modifiers, suppress bookkeeping, capture) and permission-message wording.
// No CGEventTap / real permissions are touched, so this runs without grant dialogs on macOS CI and on Linux.
#include <set>
#include <string>
#include <vector>

#include "mac/hotkey_mac_keys.h"
#include "mac/permissions_mac.h"
#include "platform/hotkey.h"
#include "test.h"

using namespace vc::platform;
using namespace vc::platform::mac;

namespace {

Binding parse_ok(const std::string& s) {
    Binding b;
    CHECK(Binding::parse(s, &b));
    return b;
}

Binding with_suppress(Binding b, bool suppress) {
    b.suppress = suppress;
    return b;
}

MacInputEvent key_event(MacInputEvent::Type type, const std::string& name, unsigned modifiers = 0) {
    MacInputEvent e;
    e.type = type;
    e.keycode = keycode_for_name(name);
    e.modifiers = modifiers;
    return e;
}

MacInputEvent flags_event(const std::string& modifier, bool pressed, unsigned modifiers) {
    MacInputEvent e;
    e.type = MacInputEvent::Type::FlagsChanged;
    e.keycode = keycode_for_name(modifier);
    e.pressed = pressed;
    e.modifiers = modifiers;
    return e;
}

MacInputEvent mouse_event(bool down, int button) {
    MacInputEvent e;
    e.type = down ? MacInputEvent::Type::MouseDown : MacInputEvent::Type::MouseUp;
    e.mouse_button = button;
    return e;
}

bool any_event(const std::vector<MatchOutcome>& out) {
    for (const auto& o : out)
        if (o.event) return true;
    return false;
}

bool any_suppress(const std::vector<MatchOutcome>& out) {
    for (const auto& o : out)
        if (o.suppress) return true;
    return false;
}

bool any_captured(const std::vector<MatchOutcome>& out) {
    for (const auto& o : out)
        if (o.captured) return true;
    return false;
}

const MatchOutcome* first_captured(const std::vector<MatchOutcome>& out) {
    for (const auto& o : out)
        if (o.captured) return &o;
    return nullptr;
}

}  // namespace

TEST(hotkey_mac_table_roundtrip) {
    std::set<int> codes;
    std::set<std::string> names;
    for (const auto& e : key_table()) {
        CHECK(e.code >= 0);
        CHECK(e.name != nullptr && e.name[0] != '\0');
        CHECK(codes.insert(e.code).second);
        CHECK(names.insert(e.name).second);
        CHECK(key_name(e.code) == e.name);
        CHECK(keycode_for_name(e.name) == e.code);
    }
    // Every canonical key class that exists on macOS maps both ways.
    for (const char* n : {"a", "z", "0", "9", "f1", "f12", "f13", "f20", "space", "enter", "tab", "escape",
                          "backspace", "capslock", "left", "right", "up", "down", "home", "end", "pageup",
                          "pagedown", "insert", "delete", "leftctrl", "rightctrl", "leftshift", "rightshift",
                          "leftalt", "rightalt", "leftmeta", "rightmeta", "numpad0", "numpad9", "numpadadd",
                          "numpadsubtract", "numpadmultiply", "numpaddivide", "numpaddecimal", "numpadenter",
                          "minus", "equals", "comma", "period", "slash", "backslash", "semicolon", "quote",
                          "leftbracket", "rightbracket", "grave"}) {
        int code = keycode_for_name(n);
        CHECK(code >= 0);
        CHECK(key_name(code) == n);
    }
    // Keys with no macOS key code are reported as unmapped rather than mapped to a wrong key.
    for (const char* n : {"f21", "f24", "printscreen", "scrolllock", "pause"}) CHECK(keycode_for_name(n) == -1);
    CHECK(key_name(9999).empty());
    CHECK(is_modifier_name("rightalt"));
    CHECK(is_modifier_name("leftmeta"));
    CHECK(!is_modifier_name("f13"));
    CHECK(!is_modifier_name("space"));
}

TEST(hotkey_mac_mouse_mapping) {
    CHECK(mouse_button_for_cg(2) == 3);  // middle
    CHECK(mouse_button_for_cg(3) == 4);  // x1 (Back)
    CHECK(mouse_button_for_cg(4) == 5);  // x2 (Forward)
    CHECK(mouse_button_for_cg(0) == 1);
    CHECK(mouse_button_for_cg(1) == 2);
    CHECK(mouse_button_for_cg(9) == 0);
    for (int b = 1; b <= 5; ++b) CHECK(mouse_button_for_cg(cg_button_for_mouse(b)) == b);
}

TEST(hotkey_mac_matcher_repeat_and_suppress) {
    MacHotkeyMatcher m;
    Binding f13 = with_suppress(parse_ok("key:f13"), true);
    m.set_bindings({f13});

    // Down fires once; auto-repeat does not re-fire but is swallowed; up fires with the stored binding.
    auto out = m.process(key_event(MacInputEvent::Type::KeyDown, "f13"));
    CHECK(out.size() == 1 && out[0].event && out[0].down && out[0].suppress);
    CHECK(out[0].which == f13);
    MacInputEvent rep = key_event(MacInputEvent::Type::KeyDown, "f13");
    rep.autorepeat = true;
    out = m.process(rep);
    CHECK(!any_event(out));
    CHECK(any_suppress(out));
    out = m.process(key_event(MacInputEvent::Type::KeyUp, "f13"));
    CHECK(out.size() == 1 && out[0].event && !out[0].down && out[0].suppress);
    CHECK(out[0].which == f13);

    // A swallowed down always swallows its up even if the bindings change mid-hold.
    out = m.process(key_event(MacInputEvent::Type::KeyDown, "f13"));
    CHECK(out.size() == 1 && out[0].event && out[0].down);
    m.set_bindings({});
    out = m.process(key_event(MacInputEvent::Type::KeyUp, "f13"));
    CHECK(out.size() == 1 && out[0].event && !out[0].down && out[0].suppress);

    // Non-suppressed binding: fires every press, never swallows.
    Binding space = with_suppress(parse_ok("key:space"), false);
    m.set_bindings({space});
    for (int i = 0; i < 2; ++i) {
        out = m.process(key_event(MacInputEvent::Type::KeyDown, "space"));
        CHECK(out.size() == 1 && out[0].event && out[0].down && !out[0].suppress);
        out = m.process(key_event(MacInputEvent::Type::KeyUp, "space"));
        CHECK(out.size() == 1 && out[0].event && !out[0].down && !out[0].suppress);
    }
    // Unmatched keys produce nothing.
    out = m.process(key_event(MacInputEvent::Type::KeyDown, "a"));
    CHECK(out.empty());
}

TEST(hotkey_mac_matcher_modifiers_and_chords) {
    MacHotkeyMatcher m;
    Binding ralt = with_suppress(parse_ok("key:rightalt"), false);
    Binding chord = with_suppress(parse_ok("key:ctrl+shift+space"), true);
    m.set_bindings({ralt, chord});

    // Right Alt (modifier-only) fires only for the right side.
    auto out = m.process(flags_event("leftalt", true, kModAlt));
    CHECK(!any_event(out));
    out = m.process(flags_event("rightalt", true, kModAlt));
    CHECK(out.size() == 1 && out[0].event && out[0].down && !out[0].suppress && out[0].which == ralt);
    out = m.process(flags_event("rightalt", false, 0));
    CHECK(out.size() == 1 && out[0].event && !out[0].down && out[0].which == ralt);
    // A second press/release fires again (no repeat lock stuck).
    out = m.process(flags_event("rightalt", true, kModAlt));
    CHECK(any_event(out));
    out = m.process(flags_event("rightalt", false, 0));
    CHECK(any_event(out));

    // Chord requires Ctrl+Shift; extra modifiers are allowed.
    out = m.process(key_event(MacInputEvent::Type::KeyDown, "space"));
    CHECK(out.empty());
    out = m.process(key_event(MacInputEvent::Type::KeyDown, "space", kModCtrl));
    CHECK(out.empty());
    out = m.process(key_event(MacInputEvent::Type::KeyDown, "space", kModCtrl | kModShift));
    CHECK(out.size() == 1 && out[0].event && out[0].down && out[0].suppress);
    // Up fires even if modifiers were released first.
    out = m.process(key_event(MacInputEvent::Type::KeyUp, "space", 0));
    CHECK(out.size() == 1 && out[0].event && !out[0].down && out[0].suppress);
    out = m.process(key_event(MacInputEvent::Type::KeyDown, "space", kModCtrl | kModShift | kModMeta));
    CHECK(out.size() == 1 && out[0].event && out[0].down);
    out = m.process(key_event(MacInputEvent::Type::KeyUp, "space"));
    CHECK(any_event(out));
}

TEST(hotkey_mac_matcher_mouse) {
    MacHotkeyMatcher m;
    Binding middle = with_suppress(parse_ok("mouse:middle"), true);
    Binding x1 = with_suppress(parse_ok("mouse:x1"), false);
    m.set_bindings({middle, x1});

    auto out = m.process(mouse_event(true, 3));
    CHECK(out.size() == 1 && out[0].event && out[0].down && out[0].suppress && out[0].which == middle);
    out = m.process(mouse_event(true, 3));  // repeated down while held: swallowed, no re-fire
    CHECK(!any_event(out) && any_suppress(out));
    out = m.process(mouse_event(false, 3));
    CHECK(out.size() == 1 && out[0].event && !out[0].down && out[0].suppress);

    out = m.process(mouse_event(true, 4));
    CHECK(out.size() == 1 && out[0].event && out[0].down && !out[0].suppress && out[0].which == x1);
    out = m.process(mouse_event(false, 4));
    CHECK(out.size() == 1 && out[0].event && !out[0].down && !out[0].suppress);

    // Unbound left click passes through untouched.
    CHECK(m.process(mouse_event(true, 1)).empty());
    CHECK(m.process(mouse_event(false, 1)).empty());
}

TEST(hotkey_mac_capture_key_and_escape) {
    MacHotkeyMatcher m;
    CHECK(!m.capturing());
    m.begin_capture();
    CHECK(m.capturing());

    // Modifier down during capture is swallowed and remembered, but does not finish capture.
    auto out = m.process(flags_event("leftctrl", true, kModCtrl));
    CHECK(m.capturing());
    CHECK(any_suppress(out));
    CHECK(!any_captured(out));
    // Next non-modifier key finishes capture with the modifiers held at that moment.
    out = m.process(key_event(MacInputEvent::Type::KeyDown, "space", kModCtrl));
    CHECK(!m.capturing());
    const MatchOutcome* c = first_captured(out);
    CHECK(c != nullptr);
    if (c) {
        CHECK(c->suppress);
        CHECK(c->captured_binding.kind == Binding::Kind::Key);
        CHECK(c->captured_binding.key == "space");
        CHECK(c->captured_binding.modifiers == kModCtrl);
    }
    // Capture ended: the following key up is not swallowed and does not re-capture.
    out = m.process(key_event(MacInputEvent::Type::KeyUp, "space", kModCtrl));
    CHECK(!any_suppress(out));
    CHECK(!any_captured(out));

    // Escape cancels with an invalid binding and is swallowed.
    m.begin_capture();
    out = m.process(key_event(MacInputEvent::Type::KeyDown, "escape"));
    CHECK(!m.capturing());
    c = first_captured(out);
    CHECK(c != nullptr);
    if (c) {
        CHECK(c->suppress);
        CHECK(!c->captured_binding.valid());
    }

    // cancel_capture() drops the active capture without a result.
    m.begin_capture();
    m.cancel_capture();
    CHECK(!m.capturing());
    CHECK(!any_captured(m.process(key_event(MacInputEvent::Type::KeyDown, "a"))));
}

TEST(hotkey_mac_capture_modifier_only_and_chord) {
    // Pressing and releasing a modifier alone yields that modifier as the key.
    MacHotkeyMatcher m;
    m.begin_capture();
    auto out = m.process(flags_event("rightalt", true, kModAlt));
    CHECK(!any_captured(out) && any_suppress(out));
    out = m.process(flags_event("rightalt", false, 0));
    const MatchOutcome* c = first_captured(out);
    CHECK(c != nullptr);
    if (c) {
        CHECK(c->captured_binding.kind == Binding::Kind::Key);
        CHECK(c->captured_binding.key == "rightalt");
        CHECK(c->captured_binding.modifiers == 0);
        CHECK(c->suppress);
    }
    CHECK(!m.capturing());

    // Pressing Ctrl then Shift then Space captures Ctrl+Shift+Space (not Ctrl when Shift is released).
    m.begin_capture();
    out = m.process(flags_event("leftctrl", true, kModCtrl));
    CHECK(!any_captured(out));
    out = m.process(flags_event("leftshift", true, kModCtrl | kModShift));
    CHECK(!any_captured(out));
    out = m.process(flags_event("leftshift", false, kModCtrl));
    CHECK(!any_captured(out));
    CHECK(m.capturing());
    out = m.process(key_event(MacInputEvent::Type::KeyDown, "space", kModCtrl));
    c = first_captured(out);
    CHECK(c != nullptr);
    if (c) {
        CHECK(c->captured_binding.key == "space");
        CHECK(c->captured_binding.modifiers == kModCtrl);
    }
    CHECK(!m.capturing());
}

TEST(hotkey_mac_capture_mouse) {
    MacHotkeyMatcher m;
    m.begin_capture();
    // Plain left/right clicks pass through and keep capture active so the user can click the Settings UI.
    auto out = m.process(mouse_event(true, 1));
    CHECK(out.empty());
    CHECK(m.capturing());
    out = m.process(mouse_event(false, 1));
    CHECK(out.empty());
    CHECK(m.capturing());
    out = m.process(mouse_event(true, 2));
    CHECK(out.empty());
    CHECK(m.capturing());
    // Middle/back/forward capture.
    out = m.process(mouse_event(true, 3));
    const MatchOutcome* c = first_captured(out);
    CHECK(c != nullptr);
    if (c) {
        CHECK(c->suppress);
        CHECK(c->captured_binding.kind == Binding::Kind::Mouse);
        CHECK(c->captured_binding.mouse_button == 3);
    }
    CHECK(!m.capturing());
}

TEST(hotkey_mac_permission_messages) {
    CHECK(permission_problem_text(true, true).empty());
    std::string ax = permission_problem_text(false, true);
    CHECK(ax.find("Accessibility") != std::string::npos);
    CHECK(ax.find("System Settings > Privacy & Security > Accessibility") != std::string::npos);
    CHECK(ax.find("enable VoiceController") != std::string::npos);
    CHECK(ax.find("restart") != std::string::npos);
    CHECK(ax.find("Input Monitoring") == std::string::npos);

    std::string im = permission_problem_text(true, false);
    CHECK(im.find("Input Monitoring") != std::string::npos);
    CHECK(im.find("System Settings > Privacy & Security > Input Monitoring") != std::string::npos);
    CHECK(im.find("enable VoiceController") != std::string::npos);
    CHECK(im.find("restart") != std::string::npos);
    CHECK(im.find("Accessibility") == std::string::npos);

    std::string both = permission_problem_text(false, false);
    CHECK(both.find("Accessibility") != std::string::npos);
    CHECK(both.find("Input Monitoring") != std::string::npos);
    CHECK(both.find("System Settings > Privacy & Security > Accessibility") != std::string::npos);
    CHECK(both.find("System Settings > Privacy & Security > Input Monitoring") != std::string::npos);
    CHECK(both.find("restart") != std::string::npos);
}
