#pragma once
// Portable push-to-talk matching state machine for HotkeyListener implementations (Windows, macOS, Linux).
// No OS headers: feed it canonical input events, read the outcome to fire callbacks and decide whether to swallow
// the OS event. Reused by the Windows low-level hooks, the macOS CGEventTap and the Linux X11/evdev listener.
//
// Rules:
//  - A key/button fires `down` when it goes down with exactly the required modifiers held; key repeats never re-fire.
//  - `up` is fired when the main key/button is released, even if its modifiers were released first.
//  - Modifier-only bindings (key:rightalt, key:leftctrl) match on their own key, ignoring Binding::modifiers.
//  - A swallowed down always swallows its up, even if the bindings change while it is held.
//  - Unmatched input is never swallowed (except while capture mode is active).
#include <string>
#include <vector>

#include "platform/hotkey.h"

namespace vc::platform {

struct InputEvent {
    Binding::Kind kind = Binding::Kind::None;  // Key or Mouse
    std::string key;                           // Key: canonical lower-case name (docs/XPLAT_ARCHITECTURE.md)
    int mouse_button = 0;                      // Mouse: 1 left, 2 right, 3 middle, 4 x1, 5 x2
    bool down = false;                         // true = key/button pressed, false = released
};

struct MatchOutcome {
    bool fire = false;      // report (down, binding) to the HotkeyListener callback
    bool down = false;      // when fire: true = pressed, false = released
    bool repeat = false;    // a repeat of input that is already down (never fires)
    bool swallow = false;   // the OS listener must consume this event
    bool captured = false;  // capture finished: call the capture callback with `binding` (invalid = cancelled)
    Binding binding;
};

class BindingMatcher {
public:
    // Replaces the active bindings. Inputs already down keep the binding they started with (including suppress).
    void set_bindings(const std::vector<Binding>& bindings);
    const std::vector<Binding>& bindings() const { return bindings_; }

    // Feed one key/button transition (down or up). Modifier state is tracked internally.
    MatchOutcome on_event(const InputEvent& e);

    // Capture mode: the next key press or mouse button completes capture and is swallowed. Plain left/right clicks
    // are ignored (so the user can still click the UI); Escape cancels; releasing a modifier pressed during capture
    // yields that modifier as the captured key.
    void begin_capture();
    bool cancel_capture();  // true when a capture was active (caller reports an invalid Binding)
    bool capturing() const { return capturing_; }

    // Forgets held keys/buttons and any active capture (e.g. listener stopped); keeps the configured bindings.
    void reset_state();

    unsigned modifiers() const { return mods_; }  // currently held modifier keys (bitmask of Modifier)

    static bool is_modifier_key(const std::string& key);
    static unsigned modifier_bit(const std::string& key);

private:
    struct Pressed {
        Binding::Kind kind = Binding::Kind::None;
        std::string key;
        int mouse_button = 0;
        bool has_binding = false;  // matched a binding on down -> fire on up
        Binding binding;           // the binding it matched (kept even if bindings change before the up)
        bool swallow_up = false;   // the down was swallowed -> swallow its up too
    };

    Pressed* find_pressed(const InputEvent& e);
    void remove_pressed(const InputEvent& e);
    MatchOutcome on_capture_event(const InputEvent& e);

    std::vector<Binding> bindings_;
    std::vector<Pressed> pressed_;
    unsigned mods_ = 0;
    bool capturing_ = false;
    std::vector<std::string> capture_mods_;  // modifiers pressed during the current capture, in press order
};

}  // namespace vc::platform
