// Portable BindingMatcher implementation. No platform headers: compiled into vc_core and vc_portable_core.
#include "platform/binding_matcher.h"

#include <algorithm>

namespace vc::platform {

bool BindingMatcher::is_modifier_key(const std::string& key) { return modifier_bit(key) != 0; }

unsigned BindingMatcher::modifier_bit(const std::string& key) {
    if (key == "leftctrl" || key == "rightctrl") return kModCtrl;
    if (key == "leftshift" || key == "rightshift") return kModShift;
    if (key == "leftalt" || key == "rightalt") return kModAlt;
    if (key == "leftmeta" || key == "rightmeta") return kModMeta;
    return 0;
}

void BindingMatcher::set_bindings(const std::vector<Binding>& bindings) {
    std::vector<Binding> cleaned;
    cleaned.reserve(bindings.size());
    for (const auto& b : bindings) {
        if (!b.valid()) continue;
        if (b.kind == Binding::Kind::Mouse && b.mouse_button < 1) continue;
        if (b.kind == Binding::Kind::Key && b.key.empty()) continue;
        cleaned.push_back(b);
    }
    bindings_ = std::move(cleaned);
}

BindingMatcher::Pressed* BindingMatcher::find_pressed(const InputEvent& e) {
    for (auto& p : pressed_) {
        if (p.kind != e.kind) continue;
        if (e.kind == Binding::Kind::Key && p.key == e.key) return &p;
        if (e.kind == Binding::Kind::Mouse && p.mouse_button == e.mouse_button) return &p;
    }
    return nullptr;
}

void BindingMatcher::remove_pressed(const InputEvent& e) {
    for (auto it = pressed_.begin(); it != pressed_.end(); ++it) {
        if (it->kind != e.kind) continue;
        if ((e.kind == Binding::Kind::Key && it->key == e.key) ||
            (e.kind == Binding::Kind::Mouse && it->mouse_button == e.mouse_button)) {
            pressed_.erase(it);
            return;
        }
    }
}

void BindingMatcher::begin_capture() {
    capturing_ = true;
    capture_mods_.clear();
}

bool BindingMatcher::cancel_capture() {
    if (!capturing_) return false;
    capturing_ = false;
    capture_mods_.clear();
    return true;
}

void BindingMatcher::reset_state() {
    pressed_.clear();
    mods_ = 0;
    capturing_ = false;
    capture_mods_.clear();
}

MatchOutcome BindingMatcher::on_capture_event(const InputEvent& e) {
    MatchOutcome out;
    if (e.kind == Binding::Kind::Key) {
        const unsigned bit = modifier_bit(e.key);
        if (e.down) {
            if (e.key == "escape") {  // Escape always cancels; it is not swallowed
                capturing_ = false;
                capture_mods_.clear();
                out.captured = true;
                out.binding = Binding{};
                return out;
            }
            if (bit) {
                if (Pressed* p = find_pressed(e)) {  // key repeat of a held modifier
                    out.repeat = true;
                    out.swallow = p->swallow_up;
                    return out;
                }
                mods_ |= bit;
                Pressed p;
                p.kind = Binding::Kind::Key;
                p.key = e.key;
                p.swallow_up = true;
                pressed_.push_back(p);
                capture_mods_.push_back(e.key);
                out.swallow = true;
                return out;
            }
            // A non-modifier key completes capture with the modifiers held right now.
            if (Pressed* p = find_pressed(e)) {
                if (p->swallow_up) {  // repeat of an already-swallowed key
                    out.repeat = true;
                    out.swallow = true;
                    return out;
                }
                p->swallow_up = true;
            } else {
                Pressed entry;
                entry.kind = Binding::Kind::Key;
                entry.key = e.key;
                entry.swallow_up = true;
                pressed_.push_back(entry);
            }
            Binding b;
            b.kind = Binding::Kind::Key;
            b.key = e.key;
            b.modifiers = mods_;
            b.suppress = true;
            capturing_ = false;
            capture_mods_.clear();
            out.captured = true;
            out.binding = b;
            out.swallow = true;
            return out;
        }

        // Key up while capturing.
        if (bit) {
            mods_ &= ~bit;
            bool swallow = false;
            if (Pressed* p = find_pressed(e)) {
                swallow = p->swallow_up;
                remove_pressed(e);
            }
            auto it = std::find(capture_mods_.begin(), capture_mods_.end(), e.key);
            if (it != capture_mods_.end()) {
                capture_mods_.erase(it);
                if (capture_mods_.empty()) {
                    // Modifier pressed and released during capture: that modifier is the captured key.
                    Binding b;
                    b.kind = Binding::Kind::Key;
                    b.key = e.key;
                    b.modifiers = 0;
                    b.suppress = true;
                    capturing_ = false;
                    out.captured = true;
                    out.binding = b;
                }
            }
            out.swallow = swallow;
            return out;
        }
        if (Pressed* p = find_pressed(e)) {
            out.swallow = p->swallow_up;
            remove_pressed(e);
        }
        return out;
    }

    if (e.kind != Binding::Kind::Mouse) return out;
    if (e.mouse_button == 1 || e.mouse_button == 2) return out;  // plain left/right click stays usable
    if (e.down) {
        if (Pressed* p = find_pressed(e)) {
            out.repeat = true;
            out.swallow = p->swallow_up;
            return out;
        }
        Pressed p;
        p.kind = Binding::Kind::Mouse;
        p.mouse_button = e.mouse_button;
        p.swallow_up = true;
        pressed_.push_back(p);
        Binding b;
        b.kind = Binding::Kind::Mouse;
        b.mouse_button = e.mouse_button;
        b.suppress = true;
        capturing_ = false;
        capture_mods_.clear();
        out.captured = true;
        out.binding = b;
        out.swallow = true;
        return out;
    }
    if (Pressed* p = find_pressed(e)) {
        out.swallow = p->swallow_up;
        remove_pressed(e);
    }
    return out;
}

MatchOutcome BindingMatcher::on_event(const InputEvent& e) {
    MatchOutcome out;
    if (e.kind == Binding::Kind::None) return out;
    if (e.kind == Binding::Kind::Key && e.key.empty()) return out;
    if (e.kind == Binding::Kind::Mouse && e.mouse_button <= 0) return out;

    if (capturing_) return on_capture_event(e);

    if (e.kind == Binding::Kind::Key) {
        const unsigned bit = modifier_bit(e.key);
        if (e.down) {
            if (bit) mods_ |= bit;
            if (Pressed* p = find_pressed(e)) {  // key repeat (or second down without an up)
                out.repeat = true;
                out.swallow = p->swallow_up;
                return out;
            }
            const Binding* match = nullptr;
            if (bit) {
                // Modifier-only binding: its own key is the trigger, Binding::modifiers is not used.
                for (const auto& b : bindings_)
                    if (b.kind == Binding::Kind::Key && b.key == e.key) { match = &b; break; }
            } else {
                for (const auto& b : bindings_)
                    if (b.kind == Binding::Kind::Key && b.key == e.key && b.modifiers == mods_) { match = &b; break; }
            }
            if (match) {
                Pressed p;
                p.kind = Binding::Kind::Key;
                p.key = e.key;
                p.has_binding = true;
                p.binding = *match;
                p.swallow_up = match->suppress;
                pressed_.push_back(p);
                out.fire = true;
                out.down = true;
                out.binding = *match;
                out.swallow = match->suppress;
            }
            return out;
        }

        // Key up: release fires even when modifiers were released before the main key.
        if (bit) mods_ &= ~bit;
        if (Pressed* p = find_pressed(e)) {
            out.swallow = p->swallow_up;
            if (p->has_binding) {
                out.fire = true;
                out.down = false;
                out.binding = p->binding;
            }
            remove_pressed(e);
        }
        return out;
    }

    // Mouse.
    if (e.down) {
        if (Pressed* p = find_pressed(e)) {
            out.repeat = true;
            out.swallow = p->swallow_up;
            return out;
        }
        const Binding* match = nullptr;
        for (const auto& b : bindings_)
            if (b.kind == Binding::Kind::Mouse && b.mouse_button == e.mouse_button) { match = &b; break; }
        if (match) {
            Pressed p;
            p.kind = Binding::Kind::Mouse;
            p.mouse_button = e.mouse_button;
            p.has_binding = true;
            p.binding = *match;
            p.swallow_up = match->suppress;
            pressed_.push_back(p);
            out.fire = true;
            out.down = true;
            out.binding = *match;
            out.swallow = match->suppress;
        }
        return out;
    }
    if (Pressed* p = find_pressed(e)) {
        out.swallow = p->swallow_up;
        if (p->has_binding) {
            out.fire = true;
            out.down = false;
            out.binding = p->binding;
        }
        remove_pressed(e);
    }
    return out;
}

}  // namespace vc::platform
