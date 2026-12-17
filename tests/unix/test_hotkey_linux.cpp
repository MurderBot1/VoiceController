// Tests for the Linux global hotkey (A08 hotkey-linux): keycode<->name tables (X11 keysym names, evdev codes),
// backend selection with injected env, BindingMatcher/CaptureSession state machines, and an X11 integration test
// that injects keys/buttons with XTest (runs when DISPLAY is set, e.g. under xvfb-run).
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "test.h"

#include "../../src/linux/hotkey_linux_internal.h"

#if defined(VC_HAVE_X11) && defined(VC_HAVE_XINPUT2) && defined(VC_HAVE_XTEST)
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
// Xlib defines None as a macro, which collides with Binding::Kind::None.
#ifdef None
#undef None
#endif
#endif

using namespace vc::platform;
using namespace vc::platform::linux_detail;

namespace {

std::vector<std::string> all_canonical_keys() {
    std::vector<std::string> keys;
    for (char c = 'a'; c <= 'z'; ++c) keys.push_back(std::string(1, c));
    for (char c = '0'; c <= '9'; ++c) keys.push_back(std::string(1, c));
    for (int i = 1; i <= 24; ++i) keys.push_back("f" + std::to_string(i));
    for (int i = 0; i <= 9; ++i) keys.push_back("numpad" + std::to_string(i));
    const char* named[] = {
        "space", "enter", "tab", "escape", "backspace", "capslock",
        "left", "right", "up", "down", "home", "end", "pageup", "pagedown", "insert", "delete",
        "leftctrl", "rightctrl", "leftshift", "rightshift", "leftalt", "rightalt", "leftmeta", "rightmeta",
        "numpadadd", "numpadsubtract", "numpadmultiply", "numpaddivide", "numpaddecimal", "numpadenter",
        "minus", "equals", "comma", "period", "slash", "backslash", "semicolon", "quote",
        "leftbracket", "rightbracket", "grave", "printscreen", "scrolllock", "pause", "menu",
    };
    for (const char* n : named) keys.push_back(n);
    return keys;
}

InputEvent key_ev(const std::string& key, bool down) {
    InputEvent e;
    e.mouse = false;
    e.key = key;
    e.down = down;
    return e;
}

InputEvent mouse_ev(int button, bool down) {
    InputEvent e;
    e.mouse = true;
    e.mouse_button = button;
    e.down = down;
    return e;
}

}  // namespace

TEST(hotkey_linux_x11_keysym_roundtrip) {
    for (const auto& key : all_canonical_keys()) {
        std::string sym = x11_keysym_name_for_canonical(key);
        CHECK(!sym.empty());
        std::string back = canonical_from_x11_keysym_name(sym);
        CHECK(back == key);
        if (back != key) std::printf("  key=%s sym=%s back=%s\n", key.c_str(), sym.c_str(), back.c_str());
    }
    CHECK(x11_keysym_name_for_canonical("notakey").empty());
    CHECK(canonical_from_x11_keysym_name("NoSuchKeysym").empty());
}

TEST(hotkey_linux_x11_button_mapping) {
    CHECK(canonical_mouse_from_x11_button(1) == 1);
    CHECK(canonical_mouse_from_x11_button(2) == 3);  // middle
    CHECK(canonical_mouse_from_x11_button(3) == 2);  // right
    CHECK(canonical_mouse_from_x11_button(8) == 4);  // x1
    CHECK(canonical_mouse_from_x11_button(9) == 5);  // x2
    CHECK(canonical_mouse_from_x11_button(4) == 0);
    for (int c = 1; c <= 5; ++c) {
        int x = x11_button_from_canonical_mouse(c);
        CHECK(x != 0);
        CHECK(canonical_mouse_from_x11_button(x) == c);
    }
}

TEST(hotkey_linux_evdev_mapping) {
    for (const auto& key : all_canonical_keys()) {
        int code = evdev_code_for_canonical(key);
        CHECK(code != 0);
        EvdevMapping m = evdev_map_code(code);
        CHECK(m.valid);
        CHECK(!m.mouse);
        CHECK(m.key == key);
        if (m.key != key) std::printf("  key=%s code=%d mapped=%s\n", key.c_str(), code, m.key.c_str());
    }
    for (int b = 1; b <= 5; ++b) {
        int code = evdev_code_for_mouse(b);
        CHECK(code != 0);
        EvdevMapping m = evdev_map_code(code);
        CHECK(m.valid);
        CHECK(m.mouse);
        CHECK(m.mouse_button == b);
    }
    CHECK(!evdev_map_code(0xffff).valid);
    CHECK(evdev_code_for_canonical("notakey") == 0);
}

TEST(hotkey_linux_backend_selection) {
    std::string reason;
    BackendProbe p;
    // Classic X11 session with reachable X server -> X11.
    p.xdg_session_type = "x11";
    p.display = ":0";
    p.x11_compiled = true;
    p.x11_display_reachable = true;
    CHECK(choose_backend(p, &reason) == Backend::X11);
    // XDG_SESSION_TYPE missing, DISPLAY alone -> X11.
    p.xdg_session_type.clear();
    CHECK(choose_backend(p, &reason) == Backend::X11);
    // Wayland session with XWayland DISPLAY -> evdev.
    p.xdg_session_type = "wayland";
    p.wayland_display = "wayland-0";
    CHECK(choose_backend(p, &reason) == Backend::Evdev);
    p.xdg_session_type.clear();
    CHECK(choose_backend(p, &reason) == Backend::Evdev);  // WAYLAND_DISPLAY set
    // No display -> evdev.
    p.wayland_display.clear();
    p.display.clear();
    CHECK(choose_backend(p, &reason) == Backend::Evdev);
    // X display configured but unreachable -> evdev.
    p.display = ":99";
    p.x11_display_reachable = false;
    CHECK(choose_backend(p, &reason) == Backend::Evdev);
    // X11 not compiled -> evdev (reason mentions X11).
    p.x11_display_reachable = true;
    p.x11_compiled = false;
    CHECK(choose_backend(p, &reason) == Backend::Evdev);
    // Env overrides.
    p.x11_compiled = true;
    p.override_backend = "evdev";
    CHECK(choose_backend(p, &reason) == Backend::Evdev);
    p.override_backend = "x11";
    CHECK(choose_backend(p, &reason) == Backend::X11);
    p.wayland_display = "wayland-0";
    CHECK(choose_backend(p, &reason) == Backend::X11);  // explicit override beats session detection
    p.display.clear();
    CHECK(choose_backend(p, &reason) == Backend::Evdev);  // but needs a reachable display
    CHECK(std::string(backend_name(Backend::X11)) == "x11");
    CHECK(std::string(backend_name(Backend::Evdev)) == "evdev");
}

TEST(hotkey_linux_matcher_repeat_and_suppress) {
    Binding f13, x1;
    CHECK(Binding::parse("key:f13", &f13));
    CHECK(Binding::parse("mouse:x1", &x1));
    BindingMatcher m;
    m.set_bindings({f13, x1});

    auto a = m.on_event(key_ev("f13", true));
    CHECK(a.emit && a.down && a.suppress && a.binding == f13);
    // Key repeat must not re-fire but must keep swallowing.
    a = m.on_event(key_ev("f13", true));
    CHECK(!a.emit && a.suppress);
    a = m.on_event(key_ev("f13", false));
    CHECK(a.emit && !a.down && a.suppress && a.binding == f13);
    a = m.on_event(key_ev("f13", false));
    CHECK(!a.emit && !a.suppress);

    // Mouse x1 works regardless of held modifiers.
    m.on_event(key_ev("leftctrl", true));
    a = m.on_event(mouse_ev(4, true));
    CHECK(a.emit && a.down && a.suppress && a.binding == x1);
    a = m.on_event(mouse_ev(4, true));
    CHECK(!a.emit && a.suppress);
    a = m.on_event(mouse_ev(4, false));
    CHECK(a.emit && !a.down && a.suppress);
    m.on_event(key_ev("leftctrl", false));
}

TEST(hotkey_linux_matcher_modifiers) {
    Binding combo, space, rightalt;
    CHECK(Binding::parse("key:ctrl+shift+space", &combo));
    CHECK(Binding::parse("key:space", &space));
    CHECK(Binding::parse("key:rightalt", &rightalt));
    BindingMatcher m;
    m.set_bindings({combo, space, rightalt});

    // Plain space hits the plain binding (first exact match).
    auto a = m.on_event(key_ev("space", true));
    CHECK(a.emit && a.binding == space);
    m.on_event(key_ev("space", false));

    // Ctrl+space must not trigger plain "space" (exact modifier requirement).
    m.on_event(key_ev("leftctrl", true));
    a = m.on_event(key_ev("space", true));
    CHECK(!a.emit);
    m.on_event(key_ev("space", false));
    m.on_event(key_ev("leftctrl", false));

    // Ctrl+Shift+Space fires; release Shift before Space still emits up.
    m.on_event(key_ev("leftctrl", true));
    m.on_event(key_ev("leftshift", true));
    a = m.on_event(key_ev("space", true));
    CHECK(a.emit && a.down && a.binding == combo);
    a = m.on_event(key_ev("space", true));
    CHECK(!a.emit);
    m.on_event(key_ev("leftshift", false));
    m.on_event(key_ev("leftctrl", false));
    a = m.on_event(key_ev("space", false));
    CHECK(a.emit && !a.down && a.binding == combo);

    // Modifier-only binding: fires on the modifier itself, repeat ignored.
    a = m.on_event(key_ev("rightalt", true));
    CHECK(a.emit && a.down && a.binding == rightalt);
    a = m.on_event(key_ev("rightalt", true));
    CHECK(!a.emit);
    a = m.on_event(key_ev("rightalt", false));
    CHECK(a.emit && !a.down && a.binding == rightalt);

    // Bindings removed while held: the swallowed up still comes with the original binding.
    Binding f13;
    CHECK(Binding::parse("key:f13", &f13));
    m.set_bindings({f13});
    a = m.on_event(key_ev("f13", true));
    CHECK(a.emit && a.down && a.suppress);
    m.set_bindings({});
    a = m.on_event(key_ev("f13", false));
    CHECK(a.emit && !a.down && a.suppress && a.binding == f13);
    // New presses no longer fire.
    a = m.on_event(key_ev("f13", true));
    CHECK(!a.emit && !a.suppress);
}

TEST(hotkey_linux_capture_session) {
    CaptureSession cap;
    Binding out;

    // Plain left/right clicks are ignored; x1 is captured.
    cap.reset();
    CHECK(!cap.on_event(mouse_ev(1, true), &out));
    CHECK(!cap.on_event(mouse_ev(1, false), &out));
    CHECK(!cap.on_event(mouse_ev(2, true), &out));
    CHECK(cap.on_event(mouse_ev(4, true), &out));
    CHECK(out.kind == Binding::Kind::Mouse && out.mouse_button == 4);

    // Escape cancels with an invalid binding.
    cap.reset();
    CHECK(cap.on_event(key_ev("escape", true), &out));
    CHECK(out.kind == Binding::Kind::None);

    // Modifiers + key captures key with held modifiers.
    cap.reset();
    CHECK(!cap.on_event(key_ev("leftctrl", true), &out));
    CHECK(!cap.on_event(key_ev("leftshift", true), &out));
    CHECK(cap.on_event(key_ev("space", true), &out));
    CHECK(out.kind == Binding::Kind::Key && out.key == "space");
    CHECK(out.modifiers == (kModCtrl | kModShift));

    // Pressing and releasing only a modifier yields that modifier as the key.
    cap.reset();
    CHECK(!cap.on_event(key_ev("rightalt", true), &out));
    CHECK(cap.on_event(key_ev("rightalt", false), &out));
    CHECK(out.kind == Binding::Kind::Key && out.key == "rightalt" && out.modifiers == 0);

    // Ctrl+Shift pressed and released with no other key yields the released modifier.
    cap.reset();
    CHECK(!cap.on_event(key_ev("leftctrl", true), &out));
    CHECK(!cap.on_event(key_ev("leftshift", true), &out));
    CHECK(!cap.on_event(key_ev("leftshift", false), &out));
    CHECK(cap.on_event(key_ev("leftctrl", false), &out));
    CHECK(out.kind == Binding::Kind::Key && out.key == "leftctrl");
}

TEST(hotkey_linux_x11_integration) {
#if defined(VC_HAVE_X11) && defined(VC_HAVE_XINPUT2) && defined(VC_HAVE_XTEST)
    if (!std::getenv("DISPLAY")) {
        std::printf("  SKIP x11 integration test: DISPLAY not set (run under xvfb-run)\n");
        return;
    }
    XInitThreads();
    auto listener = make_x11_listener();
    if (!listener) {
        std::printf("  SKIP x11 integration test: backend not compiled\n");
        return;
    }
    std::mutex mu;
    std::condition_variable cv;
    std::vector<std::pair<bool, Binding>> events;
    std::string err;
    bool ok = listener->start(
        [&](bool down, const Binding& which) {
            std::lock_guard<std::mutex> l(mu);
            events.emplace_back(down, which);
            cv.notify_all();
        },
        &err);
    CHECK(ok);
    if (!ok) {
        std::printf("  x11 start failed: %s\n", err.c_str());
        return;
    }
    Binding f13, x1;
    Display* dpy = XOpenDisplay(nullptr);
    CHECK(dpy != nullptr);
    // Xvfb / minimal X keymaps do not always map F13; pick the highest available test key.
    std::string test_key = "f13";
    KeyCode kc = 0;
    if (dpy) {
        kc = XKeysymToKeycode(dpy, XK_F13);
        if (!kc) {
            test_key = "f12";
            kc = XKeysymToKeycode(dpy, XK_F12);
        }
        if (!kc) {
            test_key = "f11";
            kc = XKeysymToKeycode(dpy, XK_F11);
        }
    }
    CHECK(Binding::parse("key:" + test_key, &f13));
    CHECK(Binding::parse("mouse:x1", &x1));
    listener->set_bindings({f13, x1});
    std::this_thread::sleep_for(std::chrono::milliseconds(250));

    if (dpy && kc) {
        CHECK(kc != 0);
        XTestFakeKeyEvent(dpy, kc, True, CurrentTime);
        XTestFakeKeyEvent(dpy, kc, False, CurrentTime);
        XSync(dpy, False);

        bool got_down = false, got_up = false;
        {
            std::unique_lock<std::mutex> l(mu);
            cv.wait_for(l, std::chrono::seconds(2), [&] {
                bool d = false, u = false;
                for (const auto& [down, b] : events) {
                    if (b == f13 && down) d = true;
                    if (b == f13 && !down) u = true;
                }
                return d && u;
            });
            for (const auto& [down, b] : events) {
                if (b == f13 && down) got_down = true;
                if (b == f13 && !down) got_up = true;
            }
        }
        CHECK(got_down);
        CHECK(got_up);

        {
            std::lock_guard<std::mutex> l(mu);
            events.clear();
        }
        XTestFakeButtonEvent(dpy, 8, True, CurrentTime);
        XTestFakeButtonEvent(dpy, 8, False, CurrentTime);
        XSync(dpy, False);
        bool mouse_down = false, mouse_up = false;
        {
            std::unique_lock<std::mutex> l(mu);
            cv.wait_for(l, std::chrono::seconds(2), [&] {
                bool d = false, u = false;
                for (const auto& [down, b] : events) {
                    if (b == x1 && down) d = true;
                    if (b == x1 && !down) u = true;
                }
                return d && u;
            });
            for (const auto& [down, b] : events) {
                if (b == x1 && down) mouse_down = true;
                if (b == x1 && !down) mouse_up = true;
            }
        }
        CHECK(mouse_down);
        CHECK(mouse_up);
    }
    if (dpy) XCloseDisplay(dpy);
    listener->stop();
#else
    std::printf("  SKIP x11 integration test: X11/XInput2/XTest not built\n");
#endif
}
