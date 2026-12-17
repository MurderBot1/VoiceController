// Portable tests for the push-to-talk matching state machine (platform/binding_matcher.h), reused by every OS
// HotkeyListener implementation.
#include <string>
#include <vector>

#include "platform/binding_matcher.h"
#include "test.h"

using namespace vc::platform;

namespace {

Binding key_binding(const std::string& s, bool suppress = true) {
    Binding b;
    CHECK(Binding::parse(s, &b));
    b.suppress = suppress;
    return b;
}

Binding mouse_binding(const std::string& s, bool suppress = true) {
    Binding b;
    CHECK(Binding::parse(s, &b));
    b.suppress = suppress;
    return b;
}

InputEvent key(const std::string& name, bool down) {
    InputEvent e;
    e.kind = Binding::Kind::Key;
    e.key = name;
    e.down = down;
    return e;
}

InputEvent mouse(int button, bool down) {
    InputEvent e;
    e.kind = Binding::Kind::Mouse;
    e.mouse_button = button;
    e.down = down;
    return e;
}

void check_fire(const MatchOutcome& o, bool down, const Binding& b, bool swallow) {
    CHECK(o.fire);
    CHECK(o.down == down);
    CHECK(!o.repeat);
    CHECK(o.swallow == swallow);
    CHECK(o.binding == b);
}

void check_silent(const MatchOutcome& o, bool swallow = false) {
    CHECK(!o.fire);
    CHECK(!o.captured);
    CHECK(o.swallow == swallow);
}

}  // namespace

TEST(matcher_ctrl_shift_space_exact_modifiers_any_order) {
    BindingMatcher m;
    const Binding target = key_binding("key:ctrl+shift+space");
    m.set_bindings({target});

    // modifiers in either order; unrelated keys ignored and not swallowed
    check_silent(m.on_event(key("leftshift", true)));
    check_silent(m.on_event(key("leftctrl", true)));
    check_silent(m.on_event(key("f7", true)));
    check_silent(m.on_event(key("f7", false)));
    check_fire(m.on_event(key("space", true)), true, target, true);
    check_fire(m.on_event(key("space", false)), false, target, true);
    check_silent(m.on_event(key("leftctrl", false)));
    check_silent(m.on_event(key("leftshift", false)));

    // missing a required modifier: no fire, no swallow
    check_silent(m.on_event(key("leftctrl", true)));
    check_silent(m.on_event(key("space", true)));
    check_silent(m.on_event(key("space", false)));
    check_silent(m.on_event(key("leftctrl", false)));

    // extra modifier: no fire
    check_silent(m.on_event(key("leftctrl", true)));
    check_silent(m.on_event(key("leftalt", true)));
    check_silent(m.on_event(key("space", true)));
    check_silent(m.on_event(key("space", false)));
    check_silent(m.on_event(key("leftalt", false)));
    check_silent(m.on_event(key("leftctrl", false)));
}

TEST(matcher_modifier_order_uses_left_right_equivalents) {
    BindingMatcher m;
    const Binding target = key_binding("key:alt+f4");
    m.set_bindings({target});

    check_silent(m.on_event(key("rightalt", true)));
    check_fire(m.on_event(key("f4", true)), true, target, true);
    check_fire(m.on_event(key("f4", false)), false, target, true);
    check_silent(m.on_event(key("rightalt", false)));
}

TEST(matcher_repeat_does_not_refire_and_up_fires_once) {
    BindingMatcher m;
    const Binding target = key_binding("key:space", false);
    m.set_bindings({target});

    auto first = m.on_event(key("space", true));
    check_fire(first, true, target, false);
    for (int i = 0; i < 5; ++i) {
        auto r = m.on_event(key("space", true));
        CHECK(r.repeat);
        CHECK(!r.fire);
        CHECK(!r.swallow);
    }
    check_fire(m.on_event(key("space", false)), false, target, false);
    // after the up, a new press fires again
    check_fire(m.on_event(key("space", true)), true, target, false);
    check_fire(m.on_event(key("space", false)), false, target, false);
}

TEST(matcher_repeat_of_swallowed_key_is_swallowed) {
    BindingMatcher m;
    const Binding target = key_binding("key:f13");
    m.set_bindings({target});

    check_fire(m.on_event(key("f13", true)), true, target, true);
    auto rep = m.on_event(key("f13", true));
    CHECK(rep.repeat);
    CHECK(!rep.fire);
    CHECK(rep.swallow);
    check_fire(m.on_event(key("f13", false)), false, target, true);
}

TEST(matcher_up_fires_even_if_modifiers_released_first) {
    BindingMatcher m;
    const Binding target = key_binding("key:ctrl+shift+space");
    m.set_bindings({target});

    check_silent(m.on_event(key("leftctrl", true)));
    check_silent(m.on_event(key("leftshift", true)));
    check_fire(m.on_event(key("space", true)), true, target, true);
    // release the modifiers while the main key is still held: no up yet
    check_silent(m.on_event(key("leftshift", false)));
    check_silent(m.on_event(key("leftctrl", false)));
    // a repeat while held still does not refire
    auto rep = m.on_event(key("space", true));
    CHECK(rep.repeat && !rep.fire && rep.swallow);
    // releasing the main key fires up even though modifiers are already up
    check_fire(m.on_event(key("space", false)), false, target, true);
    // modifier state is clean afterwards: plain space no longer matches
    check_silent(m.on_event(key("space", true)));
    check_silent(m.on_event(key("space", false)));
}

TEST(matcher_suppress_false_passes_events_through) {
    BindingMatcher m;
    const Binding target = key_binding("key:ctrl+shift+space", false);
    m.set_bindings({target});

    check_silent(m.on_event(key("leftctrl", true)));
    check_silent(m.on_event(key("leftshift", true)));
    check_fire(m.on_event(key("space", true)), true, target, false);
    auto rep = m.on_event(key("space", true));
    CHECK(rep.repeat && !rep.fire && !rep.swallow);
    check_fire(m.on_event(key("space", false)), false, target, false);
    check_silent(m.on_event(key("leftctrl", false)));
    check_silent(m.on_event(key("leftshift", false)));
}

TEST(matcher_mouse_bindings_and_plain_clicks_unmatched) {
    BindingMatcher m;
    const Binding x1 = mouse_binding("mouse:x1");
    const Binding middle = mouse_binding("mouse:middle", false);
    m.set_bindings({x1, middle});

    // unmatched plain clicks are never swallowed
    check_silent(m.on_event(mouse(1, true)));
    check_silent(m.on_event(mouse(1, false)));
    check_silent(m.on_event(mouse(2, true)));
    check_silent(m.on_event(mouse(2, false)));
    check_silent(m.on_event(mouse(5, true)));
    check_silent(m.on_event(mouse(5, false)));

    check_fire(m.on_event(mouse(4, true)), true, x1, true);
    check_fire(m.on_event(mouse(4, false)), false, x1, true);
    // middle button binding does not swallow
    check_fire(m.on_event(mouse(3, true)), true, middle, false);
    check_fire(m.on_event(mouse(3, false)), false, middle, false);
}

TEST(matcher_modifier_only_bindings_do_not_break_shortcuts_when_not_suppressed) {
    BindingMatcher m;
    const Binding ctrl = key_binding("key:leftctrl", false);
    m.set_bindings({ctrl});

    // normal Ctrl+C: everything passes through, Ctrl binding fires down/up around it
    check_fire(m.on_event(key("leftctrl", true)), true, ctrl, false);
    auto c_down = m.on_event(key("c", true));
    check_silent(c_down);
    check_silent(m.on_event(key("c", false)));
    check_fire(m.on_event(key("leftctrl", false)), false, ctrl, false);

    // right ctrl is not the bound left ctrl
    check_silent(m.on_event(key("rightctrl", true)));
    check_silent(m.on_event(key("c", true)));
    check_silent(m.on_event(key("c", false)));
    check_silent(m.on_event(key("rightctrl", false)));
    CHECK(m.modifiers() == 0);
}

TEST(matcher_modifier_only_binding_swallows_when_suppressed) {
    BindingMatcher m;
    const Binding ralt = key_binding("key:rightalt", true);
    m.set_bindings({ralt});

    check_fire(m.on_event(key("rightalt", true)), true, ralt, true);
    // right alt held counts as Alt for a chord binding? If a chord with alt is bound, it still fires.
    check_fire(m.on_event(key("rightalt", false)), false, ralt, true);
    CHECK(m.modifiers() == 0);
}

TEST(matcher_modifier_only_binding_does_not_match_when_other_modifier_bound) {
    BindingMatcher m;
    const Binding ralt = key_binding("key:rightalt");
    m.set_bindings({ralt});
    check_silent(m.on_event(key("leftalt", true)));
    check_silent(m.on_event(key("leftalt", false)));
    check_fire(m.on_event(key("rightalt", true)), true, ralt, true);
    check_fire(m.on_event(key("rightalt", false)), false, ralt, true);
}

TEST(matcher_swallowed_down_swallows_up_after_bindings_change) {
    BindingMatcher m;
    const Binding x1 = mouse_binding("mouse:x1", true);
    m.set_bindings({x1});

    auto down = m.on_event(mouse(4, true));
    check_fire(down, true, x1, true);

    // app removes the binding (or turns suppress off) while the button is held
    m.set_bindings({});
    auto up = m.on_event(mouse(4, false));
    check_fire(up, false, x1, true);  // still reports the original binding and still swallows the up

    // next press now matches nothing and passes through
    check_silent(m.on_event(mouse(4, true)));
    check_silent(m.on_event(mouse(4, false)));
}

TEST(matcher_unswallowed_down_stays_unswallowed_after_bindings_change) {
    BindingMatcher m;
    const Binding x1 = mouse_binding("mouse:x1", false);
    m.set_bindings({x1});
    check_fire(m.on_event(mouse(4, true)), true, x1, false);
    m.set_bindings({mouse_binding("mouse:x1", true)});
    // the in-flight press keeps its original binding/suppress
    check_fire(m.on_event(mouse(4, false)), false, x1, false);
    // a fresh press picks up the new binding
    const Binding suppressed = mouse_binding("mouse:x1", true);
    check_fire(m.on_event(mouse(4, true)), true, suppressed, true);
    check_fire(m.on_event(mouse(4, false)), false, suppressed, true);
}

TEST(matcher_capture_key_with_modifiers) {
    BindingMatcher m;
    m.set_bindings({key_binding("mouse:x1")});
    m.begin_capture();
    CHECK(m.capturing());

    // plain key with no modifiers
    auto out = m.on_event(key("f13", true));
    CHECK(out.captured && out.swallow && !out.fire);
    CHECK(out.binding.to_string() == "key:f13");
    CHECK(out.binding.suppress);
    CHECK(!m.capturing());
    auto up = m.on_event(key("f13", false));
    check_silent(up, true);  // up of the swallowed captured key is swallowed too

    // modifiers held at the moment of capture
    m.begin_capture();
    check_silent(m.on_event(key("leftctrl", true)), true);
    check_silent(m.on_event(key("leftshift", true)), true);
    auto chord = m.on_event(key("space", true));
    CHECK(chord.captured && chord.swallow);
    CHECK(chord.binding.to_string() == "key:ctrl+shift+space");
    check_silent(m.on_event(key("space", false)), true);
    check_silent(m.on_event(key("leftshift", false)), true);
    check_silent(m.on_event(key("leftctrl", false)), true);

    // normal matching resumes after capture
    check_silent(m.on_event(key("space", true)));
    check_silent(m.on_event(key("space", false)));
}

TEST(matcher_capture_modifier_only_release_yields_modifier) {
    BindingMatcher m;
    m.begin_capture();
    auto down = m.on_event(key("rightalt", true));
    CHECK(!down.captured);
    CHECK(down.swallow);
    auto up = m.on_event(key("rightalt", false));
    CHECK(up.captured && up.swallow);
    CHECK(up.binding.to_string() == "key:rightalt");
    CHECK(up.binding.modifiers == 0);
    CHECK(!m.capturing());
    CHECK(m.modifiers() == 0);

    // two modifiers pressed and released one after the other: the last one released is the capture
    m.begin_capture();
    check_silent(m.on_event(key("leftctrl", true)), true);
    check_silent(m.on_event(key("leftshift", true)), true);
    check_silent(m.on_event(key("leftctrl", false)), true);  // shift still held
    auto out = m.on_event(key("leftshift", false));
    CHECK(out.captured && out.swallow);
    CHECK(out.binding.to_string() == "key:leftshift");
}

TEST(matcher_capture_escape_cancels_and_is_not_swallowed) {
    BindingMatcher m;
    m.begin_capture();
    check_silent(m.on_event(key("leftctrl", true)), true);
    auto cancel = m.on_event(key("escape", true));
    CHECK(cancel.captured);
    CHECK(!cancel.binding.valid());
    CHECK(!cancel.swallow);
    CHECK(!m.capturing());
    // releasing the held modifier afterwards clears state and is swallowed
    auto up = m.on_event(key("leftctrl", false));
    CHECK(!up.fire && up.swallow);
    CHECK(m.modifiers() == 0);
    // escape up passes through
    check_silent(m.on_event(key("escape", false)));
}

TEST(matcher_capture_ignores_plain_clicks_and_accepts_other_mouse_buttons) {
    BindingMatcher m;
    m.begin_capture();
    check_silent(m.on_event(mouse(1, true)));
    check_silent(m.on_event(mouse(1, false)));
    check_silent(m.on_event(mouse(2, true)));
    check_silent(m.on_event(mouse(2, false)));
    CHECK(m.capturing());

    auto out = m.on_event(mouse(3, true));
    CHECK(out.captured && out.swallow && !out.fire);
    CHECK(out.binding.to_string() == "mouse:middle");
    CHECK(!m.capturing());
    check_silent(m.on_event(mouse(3, false)), true);

    m.begin_capture();
    auto x2 = m.on_event(mouse(5, true));
    CHECK(x2.captured && x2.binding.to_string() == "mouse:x2");
    check_silent(m.on_event(mouse(5, false)), true);
}

TEST(matcher_cancel_capture) {
    BindingMatcher m;
    CHECK(!m.cancel_capture());
    m.begin_capture();
    CHECK(m.capturing());
    CHECK(m.cancel_capture());
    CHECK(!m.capturing());
    CHECK(!m.cancel_capture());
    // after cancel, events behave normally (no capture outcome)
    check_silent(m.on_event(key("a", true)));
    check_silent(m.on_event(key("a", false)));
}

TEST(matcher_repeat_of_modifier_during_capture_does_not_duplicate) {
    BindingMatcher m;
    m.begin_capture();
    check_silent(m.on_event(key("leftctrl", true)), true);
    auto rep = m.on_event(key("leftctrl", true));
    CHECK(rep.repeat && rep.swallow && !rep.captured);
    auto up = m.on_event(key("leftctrl", false));
    CHECK(up.captured && up.swallow);
    CHECK(up.binding.to_string() == "key:leftctrl");
}

TEST(matcher_ignores_invalid_bindings_on_set) {
    BindingMatcher m;
    Binding valid = key_binding("key:a");
    Binding none;
    Binding bad_mouse;
    bad_mouse.kind = Binding::Kind::Mouse;
    bad_mouse.mouse_button = 0;
    m.set_bindings({none, bad_mouse, valid});
    CHECK(m.bindings().size() == 1);
    check_fire(m.on_event(key("a", true)), true, valid, true);
    check_fire(m.on_event(key("a", false)), false, valid, true);
}

TEST(matcher_multiple_bindings_each_trigger) {
    BindingMatcher m;
    const Binding a = key_binding("key:f13");
    const Binding b = key_binding("key:rightalt");
    const Binding c = mouse_binding("mouse:x2");
    m.set_bindings({a, b, c});

    check_fire(m.on_event(key("f13", true)), true, a, true);
    check_fire(m.on_event(key("f13", false)), false, a, true);
    check_fire(m.on_event(key("rightalt", true)), true, b, true);
    check_fire(m.on_event(key("rightalt", false)), false, b, true);
    check_fire(m.on_event(mouse(5, true)), true, c, true);
    check_fire(m.on_event(mouse(5, false)), false, c, true);
}

TEST(matcher_simultaneous_keys_are_tracked_independently) {
    BindingMatcher m;
    const Binding ctrl = key_binding("key:leftctrl", false);
    const Binding x1 = mouse_binding("mouse:x1", true);
    m.set_bindings({ctrl, x1});

    check_fire(m.on_event(key("leftctrl", true)), true, ctrl, false);
    check_fire(m.on_event(mouse(4, true)), true, x1, true);
    check_fire(m.on_event(key("leftctrl", false)), false, ctrl, false);
    check_fire(m.on_event(mouse(4, false)), false, x1, true);
}
