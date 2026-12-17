#pragma once
// Global push-to-talk input, identical on every OS. A binding is any mouse button or keyboard key (optionally with
// modifiers); the user can rebind it in Settings. Implementations: Windows (low-level hooks), macOS (CGEventTap),
// Linux (X11 XInput2/XRecord, evdev fallback for Wayland).
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace vc::platform {

enum Modifier : unsigned { kModCtrl = 1, kModShift = 2, kModAlt = 4, kModMeta = 8 };

struct Binding {
    enum class Kind { None, Mouse, Key };
    Kind kind = Kind::None;
    int mouse_button = 0;     // Mouse: 1 left, 2 right, 3 middle, 4 x1 (Back), 5 x2 (Forward)
    std::string key;          // Key: canonical lower-case name, see docs/XPLAT_ARCHITECTURE.md (a-z, 0-9, f1-f24, space, enter, tab,
                              // escape, backspace, capslock, arrows, home/end/pageup/pagedown/insert/delete, leftctrl/rightctrl,
                              // leftshift/rightshift, leftalt/rightalt, leftmeta/rightmeta, numpad0-9, punctuation names, ...)
    unsigned modifiers = 0;   // modifiers that must be held (not used when `key` is itself a modifier key)
    bool suppress = true;     // swallow the event so the foreground app does not also receive it

    // Serialised form stored in config.json: "mouse:x1", "mouse:middle", "key:f13", "key:rightalt", "key:ctrl+shift+space".
    // A list is "a|b" (either triggers push-to-talk).
    std::string to_string() const;
    static bool parse(const std::string& s, Binding* out);                   // one binding
    static std::vector<Binding> parse_list(const std::string& s);            // "a|b"; invalid parts are skipped
    static std::string list_to_string(const std::vector<Binding>&);
    std::string describe() const;                                            // "Mouse 4 (Back)", "Ctrl+Shift+Space", "Right Alt"
    bool operator==(const Binding& o) const;
    bool valid() const { return kind != Kind::None; }
};

class HotkeyListener {
public:
    using Callback = std::function<void(bool down, const Binding& which)>;  // invoked on an arbitrary thread
    virtual ~HotkeyListener() = default;

    virtual bool start(Callback cb, std::string* error) = 0;
    virtual void stop() = 0;
    virtual void set_bindings(const std::vector<Binding>& bindings) = 0;

    // Capture mode for the "press the key you want" UI: the next key press or mouse button (a plain left/right click is
    // ignored so the user can still click the UI) is swallowed and reported once; capture then ends. Escape cancels (cb gets
    // an invalid Binding).
    virtual void capture(std::function<void(const Binding&)> cb) = 0;
    virtual void cancel_capture() = 0;

    // Re-sends an input that was swallowed (e.g. a short tap) so the foreground app still receives it.
    virtual void replay(const Binding& b) = 0;

    // Non-empty when the OS blocks global input (macOS Accessibility / Input Monitoring not granted, Wayland without
    // evdev access...). Human readable, with what the user must do.
    virtual std::string permission_problem() const { return {}; }
};

// Per-OS factory (defined by the platform implementation).
std::unique_ptr<HotkeyListener> make_hotkey_listener();

}  // namespace vc::platform
