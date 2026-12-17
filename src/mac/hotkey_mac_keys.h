#pragma once
// macOS hotkey support pieces that do not need the CGEventTap itself: the CGKeyCode <-> canonical key-name table,
// mouse button mapping and the binding state machine (repeat suppression, modifier-only bindings, suppress bookkeeping,
// capture mode). Kept header-only and free of platform headers so it can be unit-tested on every OS.
//
// NOTE (A07): while A02's portable `src/platform/binding_matcher.h` is not merged yet this file carries a local
// `MacHotkeyMatcher` with the same semantics. Once A02 lands, `hotkey_mac.mm` should feed `BindingMatcher::process`
// instead; the event/outcome fields map 1:1 (down/up, which, suppress, captured).
#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "platform/hotkey.h"

namespace vc::platform::mac {

struct KeyEntry {
    int code;  // CGKeyCode (ANSI/ISO virtual key code)
    const char* name;
};

// ANSI + ISO layouts (ISO's extra key between left shift and Z has no canonical name). printscreen/scrolllock/pause
// have no macOS key codes; f21-f24 are not exposed by Apple keyboards. Unknown codes map to an empty name.
inline const std::vector<KeyEntry>& key_table() {
    static const std::vector<KeyEntry> t = {
        // letters
        {0, "a"}, {11, "b"}, {8, "c"}, {2, "d"}, {14, "e"}, {3, "f"}, {5, "g"}, {4, "h"}, {34, "i"}, {38, "j"},
        {40, "k"}, {37, "l"}, {46, "m"}, {45, "n"}, {31, "o"}, {35, "p"}, {12, "q"}, {15, "r"}, {1, "s"}, {17, "t"},
        {32, "u"}, {9, "v"}, {13, "w"}, {7, "x"}, {16, "y"}, {6, "z"},
        // digits
        {29, "0"}, {18, "1"}, {19, "2"}, {20, "3"}, {21, "4"}, {23, "5"}, {22, "6"}, {26, "7"}, {28, "8"}, {25, "9"},
        // function keys f1-f20
        {122, "f1"}, {120, "f2"}, {99, "f3"}, {118, "f4"}, {96, "f5"}, {97, "f6"}, {98, "f7"}, {100, "f8"},
        {101, "f9"}, {109, "f10"}, {103, "f11"}, {111, "f12"}, {105, "f13"}, {107, "f14"}, {113, "f15"},
        {106, "f16"}, {64, "f17"}, {79, "f18"}, {80, "f19"}, {90, "f20"},
        // editing / navigation
        {49, "space"}, {36, "enter"}, {48, "tab"}, {53, "escape"}, {51, "backspace"}, {57, "capslock"},
        {123, "left"}, {124, "right"}, {126, "up"}, {125, "down"}, {115, "home"}, {119, "end"},
        {116, "pageup"}, {121, "pagedown"}, {114, "insert"}, {117, "delete"},
        // modifiers (left/right)
        {59, "leftctrl"}, {62, "rightctrl"}, {56, "leftshift"}, {60, "rightshift"},
        {58, "leftalt"}, {61, "rightalt"}, {55, "leftmeta"}, {54, "rightmeta"},
        // keypad
        {82, "numpad0"}, {83, "numpad1"}, {84, "numpad2"}, {85, "numpad3"}, {86, "numpad4"},
        {87, "numpad5"}, {88, "numpad6"}, {89, "numpad7"}, {91, "numpad8"}, {92, "numpad9"},
        {69, "numpadadd"}, {78, "numpadsubtract"}, {67, "numpadmultiply"}, {75, "numpaddivide"},
        {65, "numpaddecimal"}, {76, "numpadenter"},
        // punctuation
        {27, "minus"}, {24, "equals"}, {43, "comma"}, {47, "period"}, {44, "slash"}, {42, "backslash"},
        {41, "semicolon"}, {39, "quote"}, {33, "leftbracket"}, {30, "rightbracket"}, {50, "grave"},
    };
    return t;
}

inline std::string key_name(int keycode) {
    for (const auto& e : key_table())
        if (e.code == keycode) return e.name;
    return {};
}

inline int keycode_for_name(const std::string& name) {
    for (const auto& e : key_table())
        if (name == e.name) return e.code;
    return -1;
}

inline bool is_modifier_name(const std::string& k) {
    return k == "leftctrl" || k == "rightctrl" || k == "leftshift" || k == "rightshift" ||
           k == "leftalt" || k == "rightalt" || k == "leftmeta" || k == "rightmeta";
}

// Canonical modifier name for a modifier CGKeyCode, empty for non-modifiers.
inline std::string modifier_name_for_keycode(int keycode) { return key_name(keycode); }

// Binding mouse numbering (1 left, 2 right, 3 middle, 4 x1/Back, 5 x2/Forward) <-> CGEvent button numbers
// (kCGMouseEventButtonNumber: 0 left, 1 right, 2 middle, 3 x1, 4 x2). Returns 0 for unknown CG buttons.
inline int mouse_button_for_cg(int cg_button) {
    switch (cg_button) {
        case 0: return 1;
        case 1: return 2;
        case 2: return 3;
        case 3: return 4;
        case 4: return 5;
        default: return 0;
    }
}

inline int cg_button_for_mouse(int binding_button) { return binding_button - 1; }

// One platform-neutral input event as extracted from a CGEvent by hotkey_mac.mm.
struct MacInputEvent {
    enum class Type { KeyDown, KeyUp, FlagsChanged, MouseDown, MouseUp };
    Type type = Type::KeyDown;
    int keycode = -1;          // CGKeyCode for key/flag events
    int mouse_button = 0;      // Binding numbering for mouse events
    unsigned modifiers = 0;    // kMod* bits held (device-side flags folded together)
    bool pressed = false;      // FlagsChanged: true when the modifier went down
    bool autorepeat = false;   // KeyDown with kCGKeyboardEventAutorepeat set
};

// Result for one input event: optional binding callback plus whether the OS event should be swallowed.
struct MatchOutcome {
    bool event = false;             // true => invoke Callback(down, which)
    bool down = false;
    Binding which;
    bool suppress = false;          // true => swallow the CGEvent (return nullptr from the tap)
    bool captured = false;          // true => capture finished; captured_binding invalid means cancelled
    Binding captured_binding;
};

class MacHotkeyMatcher {
public:
    void set_bindings(std::vector<Binding> bindings) { bindings_ = std::move(bindings); }
    const std::vector<Binding>& bindings() const { return bindings_; }

    void begin_capture() {
        capturing_ = true;
        pending_modifier_.clear();
    }
    void cancel_capture() {
        capturing_ = false;
        pending_modifier_.clear();
    }
    bool capturing() const { return capturing_; }

    std::vector<MatchOutcome> process(const MacInputEvent& e) {
        switch (e.type) {
            case MacInputEvent::Type::KeyDown: return process_key(e, true);
            case MacInputEvent::Type::KeyUp: return process_key(e, false);
            case MacInputEvent::Type::FlagsChanged: return process_flags(e);
            case MacInputEvent::Type::MouseDown: return process_mouse(e, true);
            case MacInputEvent::Type::MouseUp: return process_mouse(e, false);
        }
        return {};
    }

private:
    struct PressKey {
        Binding::Kind kind = Binding::Kind::None;
        int mouse_button = 0;
        std::string key;
        bool operator<(const PressKey& o) const {
            if (kind != o.kind) return kind < o.kind;
            if (mouse_button != o.mouse_button) return mouse_button < o.mouse_button;
            return key < o.key;
        }
    };
    struct Active {
        Binding binding;
        bool suppress = false;
    };

    static PressKey key_identity(const std::string& name) {
        PressKey k;
        k.kind = Binding::Kind::Key;
        k.key = name;
        return k;
    }
    static PressKey mouse_identity(int button) {
        PressKey k;
        k.kind = Binding::Kind::Mouse;
        k.mouse_button = button;
        return k;
    }

    void finish_capture(const Binding& b, bool suppress, std::vector<MatchOutcome>& out) {
        capturing_ = false;
        pending_modifier_.clear();
        MatchOutcome o;
        o.captured = true;
        o.captured_binding = b;
        o.suppress = suppress;
        out.push_back(std::move(o));
    }

    std::vector<MatchOutcome> process_key(const MacInputEvent& e, bool down) {
        std::vector<MatchOutcome> out;
        std::string name = key_name(e.keycode);
        if (name.empty()) return out;
        bool mod = is_modifier_name(name);

        if (capturing_) {
            if (down) {
                if (!mod && name == "escape") {
                    finish_capture(Binding{}, true, out);
                    return out;
                }
                if (mod) {
                    // Some systems deliver modifier down as a key event; remember it and swallow it.
                    pending_modifier_ = name;
                    MatchOutcome o;
                    o.suppress = true;
                    out.push_back(std::move(o));
                    return out;
                }
                Binding b;
                b.kind = Binding::Kind::Key;
                b.key = name;
                b.modifiers = e.modifiers;
                b.suppress = true;
                finish_capture(b, true, out);
                return out;
            }
            // Key up during capture (non-modifier keys are only seen if they went down during capture).
            MatchOutcome o;
            o.suppress = true;
            out.push_back(std::move(o));
            return out;
        }

        if (mod) {
            // Modifier-only bindings: track press/release separately from flagsChanged so synthetic key events work.
            PressKey id = key_identity(name);
            if (!down) {
                auto it = active_.find(id);
                if (it != active_.end()) {
                    MatchOutcome o;
                    o.event = true;
                    o.down = false;
                    o.which = it->second.binding;
                    o.suppress = it->second.suppress;
                    active_.erase(it);
                    out.push_back(std::move(o));
                }
                return out;
            }
            if (active_.count(id)) return out;
            for (const auto& b : bindings_) {
                if (b.kind != Binding::Kind::Key || b.key != name) continue;
                active_[id] = Active{b, b.suppress};
                MatchOutcome o;
                o.event = true;
                o.down = true;
                o.which = b;
                o.suppress = b.suppress;
                out.push_back(std::move(o));
                break;
            }
            return out;
        }

        PressKey id = key_identity(name);
        if (down) {
            auto it = active_.find(id);
            if (it != active_.end()) {
                // Auto-repeat: do not re-fire, but keep swallowing repeats of a suppressed binding.
                if (it->second.suppress) {
                    MatchOutcome o;
                    o.suppress = true;
                    out.push_back(std::move(o));
                }
                return out;
            }
            for (const auto& b : bindings_) {
                if (b.kind != Binding::Kind::Key || b.key != name) continue;
                if ((e.modifiers & b.modifiers) != b.modifiers) continue;
                active_[id] = Active{b, b.suppress};
                MatchOutcome o;
                o.event = true;
                o.down = true;
                o.which = b;
                o.suppress = b.suppress;
                out.push_back(std::move(o));
                break;
            }
            return out;
        }
        auto it = active_.find(id);
        if (it != active_.end()) {
            MatchOutcome o;
            o.event = true;
            o.down = false;
            o.which = it->second.binding;
            o.suppress = it->second.suppress;
            active_.erase(it);
            out.push_back(std::move(o));
        }
        return out;
    }

    std::vector<MatchOutcome> process_flags(const MacInputEvent& e) {
        std::vector<MatchOutcome> out;
        std::string name = key_name(e.keycode);
        if (name.empty()) return out;

        if (capturing_) {
            MatchOutcome o;
            o.suppress = true;
            if (e.pressed) {
                // Only a single modifier pressed and released becomes a modifier-only capture result; if more
                // modifiers are held this is likely a chord, so wait for the main key.
                unsigned bits = 0;
                if (e.modifiers & kModCtrl) ++bits;
                if (e.modifiers & kModShift) ++bits;
                if (e.modifiers & kModAlt) ++bits;
                if (e.modifiers & kModMeta) ++bits;
                pending_modifier_ = bits <= 1 ? name : std::string();
            } else if (!pending_modifier_.empty() && name == pending_modifier_) {
                pending_modifier_.clear();
                Binding b;
                b.kind = Binding::Kind::Key;
                b.key = name;
                b.modifiers = 0;
                b.suppress = true;
                finish_capture(b, true, out);
                return out;
            }
            out.push_back(std::move(o));
            return out;
        }

        if (!is_modifier_name(name)) return out;
        PressKey id = key_identity(name);
        if (!e.pressed) {
            auto it = active_.find(id);
            if (it != active_.end()) {
                MatchOutcome o;
                o.event = true;
                o.down = false;
                o.which = it->second.binding;
                o.suppress = it->second.suppress;
                active_.erase(it);
                out.push_back(std::move(o));
            }
            return out;
        }
        if (active_.count(id)) return out;
        for (const auto& b : bindings_) {
            if (b.kind != Binding::Kind::Key || b.key != name) continue;
            active_[id] = Active{b, b.suppress};
            MatchOutcome o;
            o.event = true;
            o.down = true;
            o.which = b;
            o.suppress = b.suppress;
            out.push_back(std::move(o));
            break;
        }
        return out;
    }

    std::vector<MatchOutcome> process_mouse(const MacInputEvent& e, bool down) {
        std::vector<MatchOutcome> out;
        if (e.mouse_button <= 0) return out;
        // Plain left/right clicks are ignored during capture so the user can click the Settings UI.
        bool plain_click = e.mouse_button == 1 || e.mouse_button == 2;

        if (capturing_) {
            if (!down) {
                return out;  // let the matching up through (not swallowed, not a result)
            }
            if (plain_click) return out;
            Binding b;
            b.kind = Binding::Kind::Mouse;
            b.mouse_button = e.mouse_button;
            b.modifiers = 0;
            b.suppress = true;
            finish_capture(b, true, out);
            return out;
        }

        PressKey id = mouse_identity(e.mouse_button);
        if (down) {
            auto it = active_.find(id);
            if (it != active_.end()) {
                if (it->second.suppress) {
                    MatchOutcome o;
                    o.suppress = true;
                    out.push_back(std::move(o));
                }
                return out;
            }
            for (const auto& b : bindings_) {
                if (b.kind != Binding::Kind::Mouse || b.mouse_button != e.mouse_button) continue;
                if ((e.modifiers & b.modifiers) != b.modifiers) continue;
                active_[id] = Active{b, b.suppress};
                MatchOutcome o;
                o.event = true;
                o.down = true;
                o.which = b;
                o.suppress = b.suppress;
                out.push_back(std::move(o));
                break;
            }
            return out;
        }
        auto it = active_.find(id);
        if (it != active_.end()) {
            MatchOutcome o;
            o.event = true;
            o.down = false;
            o.which = it->second.binding;
            o.suppress = it->second.suppress;
            active_.erase(it);
            out.push_back(std::move(o));
        }
        return out;
    }

    std::vector<Binding> bindings_;
    bool capturing_ = false;
    std::string pending_modifier_;
    std::map<PressKey, Active> active_;
};

}  // namespace vc::platform::mac
