// Linux global hotkey (A08 hotkey-linux): shared pure logic (X11 keysym name mapping, mouse button mapping, backend
// selection) and the make_hotkey_listener() factory. The BindingMatcher/CaptureSession state machines live in
// hotkey_linux_internal.h (temporary local matcher until A02's shared src/platform/binding_matcher.h merges).
#include <cctype>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "linux/hotkey_linux_internal.h"
#include "platform/hotkey.h"

namespace vc::platform {
namespace linux_detail {

// ---------------------------------------------------------------------------------------------------- X11 keysym names

std::string x11_keysym_name_for_canonical(const std::string& key) {
    if (key.size() == 1) {
        if (key[0] >= 'a' && key[0] <= 'z') return key;
        if (key[0] >= '0' && key[0] <= '9') return key;
        return {};
    }
    if (key.size() >= 2 && key.size() <= 3 && key[0] == 'f') {
        int n = 0;
        bool digits = true;
        for (size_t i = 1; i < key.size(); ++i) {
            if (key[i] < '0' || key[i] > '9') digits = false;
            else n = n * 10 + (key[i] - '0');
        }
        if (digits && n >= 1 && n <= 24) return "F" + std::to_string(n);
    }
    if (key.size() == 7 && key.compare(0, 6, "numpad") == 0 && key[6] >= '0' && key[6] <= '9')
        return std::string("KP_") + key[6];

    static const std::pair<const char*, const char*> kMap[] = {
        {"space", "space"}, {"enter", "Return"}, {"tab", "Tab"}, {"escape", "Escape"},
        {"backspace", "BackSpace"}, {"capslock", "Caps_Lock"},
        {"left", "Left"}, {"right", "Right"}, {"up", "Up"}, {"down", "Down"},
        {"home", "Home"}, {"end", "End"}, {"pageup", "Prior"}, {"pagedown", "Next"},
        {"insert", "Insert"}, {"delete", "Delete"},
        {"leftctrl", "Control_L"}, {"rightctrl", "Control_R"},
        {"leftshift", "Shift_L"}, {"rightshift", "Shift_R"},
        {"leftalt", "Alt_L"}, {"rightalt", "Alt_R"},
        {"leftmeta", "Super_L"}, {"rightmeta", "Super_R"},
        {"numpadadd", "KP_Add"}, {"numpadsubtract", "KP_Subtract"}, {"numpadmultiply", "KP_Multiply"},
        {"numpaddivide", "KP_Divide"}, {"numpaddecimal", "KP_Decimal"}, {"numpadenter", "KP_Enter"},
        {"minus", "minus"}, {"equals", "equal"}, {"comma", "comma"}, {"period", "period"},
        {"slash", "slash"}, {"backslash", "backslash"}, {"semicolon", "semicolon"},
        {"quote", "apostrophe"}, {"leftbracket", "bracketleft"}, {"rightbracket", "bracketright"},
        {"grave", "grave"}, {"printscreen", "Print"}, {"scrolllock", "Scroll_Lock"},
        {"pause", "Pause"}, {"menu", "Menu"},
    };
    for (const auto& [canon, sym] : kMap)
        if (key == canon) return sym;
    return {};
}

std::string canonical_from_x11_keysym_name(const std::string& name) {
    if (name.empty()) return {};
    if (name.size() == 1) {
        char c = name[0];
        if (c >= 'a' && c <= 'z') return name;
        if (c >= 'A' && c <= 'Z') return std::string(1, static_cast<char>(c - 'A' + 'a'));
        if (c >= '0' && c <= '9') return name;
        switch (c) {
            case '-': return "minus";
            case '=': return "equals";
            case ',': return "comma";
            case '.': return "period";
            case '/': return "slash";
            case '\\': return "backslash";
            case ';': return "semicolon";
            case '\'': return "quote";
            case '[': return "leftbracket";
            case ']': return "rightbracket";
            case '`': return "grave";
            default: return {};
        }
    }
    if (name.size() >= 2 && name.size() <= 3 && name[0] == 'F') {
        int n = 0;
        bool digits = true;
        for (size_t i = 1; i < name.size(); ++i) {
            if (name[i] < '0' || name[i] > '9') digits = false;
            else n = n * 10 + (name[i] - '0');
        }
        if (digits && n >= 1 && n <= 24) return "f" + std::to_string(n);
    }
    if (name.size() == 4 && name.compare(0, 3, "KP_") == 0 && name[3] >= '0' && name[3] <= '9')
        return std::string("numpad") + name[3];

    static const std::pair<const char*, const char*> kMap[] = {
        {"space", "space"}, {"Return", "enter"}, {"Tab", "tab"}, {"Escape", "escape"},
        {"BackSpace", "backspace"}, {"Caps_Lock", "capslock"},
        {"Left", "left"}, {"Right", "right"}, {"Up", "up"}, {"Down", "down"},
        {"Home", "home"}, {"End", "end"}, {"Prior", "pageup"}, {"Next", "pagedown"},
        {"Insert", "insert"}, {"Delete", "delete"},
        {"Control_L", "leftctrl"}, {"Control_R", "rightctrl"},
        {"Shift_L", "leftshift"}, {"Shift_R", "rightshift"},
        {"Alt_L", "leftalt"}, {"Alt_R", "rightalt"},
        {"Super_L", "leftmeta"}, {"Super_R", "rightmeta"},
        {"Meta_L", "leftalt"}, {"Meta_R", "rightalt"},
        {"KP_Add", "numpadadd"}, {"KP_Subtract", "numpadsubtract"}, {"KP_Multiply", "numpadmultiply"},
        {"KP_Divide", "numpaddivide"}, {"KP_Decimal", "numpaddecimal"}, {"KP_Enter", "numpadenter"},
        {"minus", "minus"}, {"equal", "equals"}, {"comma", "comma"}, {"period", "period"},
        {"slash", "slash"}, {"backslash", "backslash"}, {"semicolon", "semicolon"},
        {"apostrophe", "quote"}, {"bracketleft", "leftbracket"}, {"bracketright", "rightbracket"},
        {"grave", "grave"}, {"Print", "printscreen"}, {"Scroll_Lock", "scrolllock"},
        {"Pause", "pause"}, {"Menu", "menu"},
        {"KP_Home", "numpad7"}, {"KP_Up", "numpad8"}, {"KP_Prior", "numpad9"},
        {"KP_Left", "numpad4"}, {"KP_Begin", "numpad5"}, {"KP_Right", "numpad6"},
        {"KP_End", "numpad1"}, {"KP_Down", "numpad2"}, {"KP_Next", "numpad3"},
        {"KP_Insert", "numpad0"},
    };
    for (const auto& [sym, canon] : kMap)
        if (name == sym) return canon;
    return {};
}

int canonical_mouse_from_x11_button(int x11_button) {
    switch (x11_button) {
        case 1: return 1;  // left
        case 3: return 2;  // right
        case 2: return 3;  // middle
        case 8: return 4;  // x1 (Back)
        case 9: return 5;  // x2 (Forward)
        default: return 0;
    }
}

int x11_button_from_canonical_mouse(int canonical) {
    switch (canonical) {
        case 1: return 1;
        case 2: return 3;
        case 3: return 2;
        case 4: return 8;
        case 5: return 9;
        default: return 0;
    }
}

// ---------------------------------------------------------------------------------------------------- backend selection

Backend choose_backend(const BackendProbe& p, std::string* reason) {
    std::string ov = p.override_backend;
    for (char& c : ov) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const bool x11_ok = p.x11_compiled && p.x11_display_reachable && !p.display.empty();

    if (ov == "evdev") {
        if (reason) *reason = "VC_HOTKEY_BACKEND=evdev";
        return Backend::Evdev;
    }
    if (ov == "x11") {
        if (x11_ok) {
            if (reason) *reason = "VC_HOTKEY_BACKEND=x11";
            return Backend::X11;
        }
        if (reason) *reason = "VC_HOTKEY_BACKEND=x11 requested but no usable X11/XInput2 display; using evdev";
        return Backend::Evdev;
    }

    std::string session = p.xdg_session_type;
    for (char& c : session) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const bool wayland = !p.wayland_display.empty() || session == "wayland";
    if (wayland) {
        if (reason) *reason = "Wayland session (XDG_SESSION_TYPE/WAYLAND_DISPLAY); using evdev";
        return Backend::Evdev;
    }
    if (p.display.empty()) {
        if (reason) *reason = "no DISPLAY set; using evdev";
        return Backend::Evdev;
    }
    if (!p.x11_compiled) {
        if (reason) *reason = "X11/XInput2 support not built; using evdev";
        return Backend::Evdev;
    }
    if (!p.x11_display_reachable) {
        if (reason) *reason = "cannot connect to X display; using evdev";
        return Backend::Evdev;
    }
    if (reason) *reason = "X11 session with reachable display; using X11";
    return Backend::X11;
}

const char* backend_name(Backend b) { return b == Backend::X11 ? "x11" : "evdev"; }

}  // namespace linux_detail

// ---------------------------------------------------------------------------------------------------- factory

namespace {

std::string env_or_empty(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

class UnavailableListener : public HotkeyListener {
public:
    explicit UnavailableListener(std::string why) : why_(std::move(why)) {}
    bool start(Callback, std::string* error) override {
        if (error) *error = why_;
        return false;
    }
    void stop() override {}
    void set_bindings(const std::vector<Binding>&) override {}
    void capture(std::function<void(const Binding&)> cb) override {
        if (cb) cb(Binding());
    }
    void cancel_capture() override {}
    void replay(const Binding&) override {}
    std::string permission_problem() const override { return why_; }

private:
    std::string why_;
};

}  // namespace

std::unique_ptr<HotkeyListener> make_hotkey_listener() {
    using namespace linux_detail;
    BackendProbe probe;
    probe.override_backend = env_or_empty("VC_HOTKEY_BACKEND");
    probe.xdg_session_type = env_or_empty("XDG_SESSION_TYPE");
    probe.wayland_display = env_or_empty("WAYLAND_DISPLAY");
    probe.display = env_or_empty("DISPLAY");
    probe.x11_compiled = x11_backend_compiled();
    probe.x11_display_reachable = probe.x11_compiled ? x11_display_reachable() : false;

    std::string reason;
    Backend choice = choose_backend(probe, &reason);
    if (choice == Backend::X11) {
        if (auto l = make_x11_listener()) return l;
        reason = "X11 backend unavailable; using evdev";
        choice = Backend::Evdev;
    }
    if (choice == Backend::Evdev && evdev_backend_available()) {
        if (auto l = make_evdev_listener()) return l;
    }
    return std::make_unique<UnavailableListener>(
        reason.empty()
            ? std::string("No global input backend is available: build with X11/XInput2 (libxi-dev) or ensure "
                          "/dev/input is accessible.")
            : reason);
}

}  // namespace vc::platform
