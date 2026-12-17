#pragma once
// Linux hotkey internal helpers (A08 hotkey-linux), shared by hotkey_linux.cpp, hotkey_x11.cpp, hotkey_evdev.cpp
// and tests/unix/test_hotkey_linux.cpp. Pure logic only: no X11 or Linux kernel headers here.
//
// NOTE: BindingMatcher is the temporary local matcher until A02's portable src/platform/binding_matcher.h/.cpp
// merges. When it does, delete this class and have hotkey_x11.cpp / hotkey_evdev.cpp use A02's matcher.
#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "platform/hotkey.h"

namespace vc::platform {
namespace linux_detail {

struct InputEvent {
    bool mouse = false;
    int mouse_button = 0;  // canonical Binding::mouse_button (1 left, 2 right, 3 middle, 4 x1, 5 x2)
    std::string key;       // canonical key name
    bool down = false;
};

struct MatchAction {
    bool emit = false;
    bool down = false;
    bool suppress = false;
    Binding binding;
};

inline bool is_modifier_key_name(const std::string& k) {
    return k == "leftctrl" || k == "rightctrl" || k == "leftshift" || k == "rightshift" || k == "leftalt" ||
           k == "rightalt" || k == "leftmeta" || k == "rightmeta";
}

inline unsigned modifier_bit_name(const std::string& k) {
    if (k == "leftctrl" || k == "rightctrl") return kModCtrl;
    if (k == "leftshift" || k == "rightshift") return kModShift;
    if (k == "leftalt" || k == "rightalt") return kModAlt;
    if (k == "leftmeta" || k == "rightmeta") return kModMeta;
    return 0;
}

// Matches raw key/button events against bindings:
//  - fires when the trigger goes down with the required modifiers held (exact match for key bindings; modifier-only
//    bindings ignore other held modifiers; mouse bindings ignore modifiers);
//  - repeats never re-fire: exactly one down until the trigger is released;
//  - up is emitted on trigger release even if modifiers were released first or bindings changed meanwhile;
//  - suppress is returned per event and an active swallowed press always swallows its release.
class BindingMatcher {
public:
    void set_bindings(const std::vector<Binding>& bindings) { bindings_ = bindings; }

    void reset_pressed() {
        mods_down_.clear();
        pressed_.clear();
        active_.clear();
    }

    void reset_all() {
        reset_pressed();
        bindings_.clear();
    }

    MatchAction on_event(const InputEvent& ev) {
        MatchAction out;
        const bool is_key = !ev.mouse && !ev.key.empty();
        const bool is_mod = is_key && is_modifier_key_name(ev.key);
        const std::string id = trigger_id(ev);
        if (id.empty()) return out;

        if (ev.down) {
            if (is_mod) {
                if (!mods_down_.insert(ev.key).second) {
                    auto it = active_.find(id);
                    if (it != active_.end()) out.suppress = it->second.suppress;
                    return out;
                }
            }
            if (pressed_.count(id)) {
                auto it = active_.find(id);
                if (it != active_.end()) out.suppress = it->second.suppress;
                return out;
            }
            pressed_.insert(id);

            const Binding* match = find_binding(ev);
            if (match) {
                Active a;
                a.binding = *match;
                a.suppress = match->suppress;
                active_[id] = a;
                out.emit = true;
                out.down = true;
                out.suppress = a.suppress;
                out.binding = a.binding;
            }
            return out;
        }

        if (is_mod) mods_down_.erase(ev.key);
        auto it = active_.find(id);
        if (it != active_.end()) {
            out.emit = true;
            out.down = false;
            out.suppress = it->second.suppress;
            out.binding = it->second.binding;
            active_.erase(it);
        }
        pressed_.erase(id);
        return out;
    }

private:
    struct Active {
        Binding binding;
        bool suppress = false;
    };

    static std::string trigger_id(const InputEvent& ev) {
        if (ev.mouse) {
            if (ev.mouse_button < 1 || ev.mouse_button > 5) return {};
            return "m:" + std::to_string(ev.mouse_button);
        }
        if (ev.key.empty()) return {};
        return "k:" + ev.key;
    }

    unsigned held_mods() const {
        unsigned m = 0;
        for (const auto& k : mods_down_) m |= modifier_bit_name(k);
        return m;
    }

    const Binding* find_binding(const InputEvent& ev) const {
        if (ev.mouse) {
            for (const auto& b : bindings_) {
                if (b.kind == Binding::Kind::Mouse && b.mouse_button == ev.mouse_button) return &b;
            }
            return nullptr;
        }
        if (ev.key.empty()) return nullptr;
        const bool is_mod = is_modifier_key_name(ev.key);
        const unsigned mods = held_mods();
        for (const auto& b : bindings_) {
            if (b.kind != Binding::Kind::Key || b.key != ev.key) continue;
            if (is_mod) return &b;  // modifiers are not used when the key is itself a modifier key
            if (b.modifiers == mods) return &b;
        }
        return nullptr;
    }

    std::vector<Binding> bindings_;
    std::set<std::string> mods_down_;
    std::set<std::string> pressed_;
    std::map<std::string, Active> active_;
};

class CaptureSession {
public:
    void reset() { held_mods_.clear(); }

    // Returns true once capture finished; out gets the captured binding (Kind::None when cancelled by Escape).
    // Plain left/right mouse clicks are ignored so the user can still click the UI.
    bool on_event(const InputEvent& ev, Binding* out) {
        if (ev.mouse) {
            if (!ev.down) return false;
            if (ev.mouse_button == 1 || ev.mouse_button == 2) return false;
            if (ev.mouse_button < 1 || ev.mouse_button > 5) return false;
            Binding b;
            b.kind = Binding::Kind::Mouse;
            b.mouse_button = ev.mouse_button;
            if (out) *out = b;
            return true;
        }
        if (ev.key.empty()) return false;
        const bool is_mod = is_modifier_key_name(ev.key);
        if (ev.down) {
            if (is_mod) {
                held_mods_.insert(ev.key);
                return false;
            }
            if (ev.key == "escape") {
                if (out) *out = Binding();
                return true;
            }
            Binding b;
            b.kind = Binding::Kind::Key;
            b.key = ev.key;
            b.modifiers = held_bits();
            if (out) *out = b;
            return true;
        }
        if (is_mod) {
            held_mods_.erase(ev.key);
            // Releasing the last held modifier without having pressed another key reports that modifier itself.
            if (held_mods_.empty()) {
                Binding b;
                b.kind = Binding::Kind::Key;
                b.key = ev.key;
                if (out) *out = b;
                return true;
            }
        }
        return false;
    }

private:
    unsigned held_bits() const {
        unsigned m = 0;
        for (const auto& k : held_mods_) m |= modifier_bit_name(k);
        return m;
    }
    std::set<std::string> held_mods_;
};

// ---- X11 keysym names (pure mapping, implemented in hotkey_linux.cpp)
std::string x11_keysym_name_for_canonical(const std::string& key);
std::string canonical_from_x11_keysym_name(const std::string& name);
int canonical_mouse_from_x11_button(int x11_button);
int x11_button_from_canonical_mouse(int canonical);

// ---- evdev mapping (implemented in hotkey_evdev.cpp)
struct EvdevMapping {
    bool valid = false;
    bool mouse = false;
    int mouse_button = 0;
    std::string key;
};
EvdevMapping evdev_map_code(int code);
int evdev_code_for_canonical(const std::string& key);
int evdev_code_for_mouse(int button);

// ---- backend selection (implemented in hotkey_linux.cpp)
enum class Backend { X11, Evdev };

struct BackendProbe {
    std::string override_backend;  // VC_HOTKEY_BACKEND: "x11" | "evdev"
    std::string xdg_session_type;  // XDG_SESSION_TYPE
    std::string wayland_display;   // WAYLAND_DISPLAY
    std::string display;           // DISPLAY
    bool x11_display_reachable = false;
    bool x11_compiled = false;     // X11 + XInput2 backend available in this build
};

Backend choose_backend(const BackendProbe& p, std::string* reason);
const char* backend_name(Backend b);

// ---- backends (implemented in hotkey_x11.cpp / hotkey_evdev.cpp)
std::unique_ptr<HotkeyListener> make_x11_listener();
std::unique_ptr<HotkeyListener> make_evdev_listener();
bool x11_backend_compiled();
bool x11_display_reachable();
bool evdev_backend_available();

}  // namespace linux_detail
}  // namespace vc::platform
