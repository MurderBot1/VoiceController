// Portable Binding implementation (serialisation, parsing, user-facing names). No platform headers.
#include "platform/hotkey.h"

#include <cctype>
#include <vector>

#include "platform/binding_util.h"

namespace vc::platform {
namespace {

std::string trim_copy(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string lower_copy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool is_letter_or_digit(const std::string& k) {
    if (k.size() != 1) return false;
    char c = k[0];
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

bool is_function_key(const std::string& k) {
    if (k.size() < 2 || k.size() > 3 || k[0] != 'f') return false;
    if (k[1] == '0') return false;  // f01 is not canonical
    int n = 0;
    for (size_t i = 1; i < k.size(); ++i) {
        if (k[i] < '0' || k[i] > '9') return false;
        n = n * 10 + (k[i] - '0');
    }
    return n >= 1 && n <= 24;
}

bool is_numpad_digit(const std::string& k) {
    return k.size() == 7 && k.compare(0, 6, "numpad") == 0 && k[6] >= '0' && k[6] <= '9';
}

const char* const kNamedKeys[] = {
    "space", "enter", "tab", "escape", "backspace", "capslock",
    "left", "right", "up", "down", "home", "end", "pageup", "pagedown", "insert", "delete",
    "leftctrl", "rightctrl", "leftshift", "rightshift", "leftalt", "rightalt", "leftmeta", "rightmeta",
    "numpadadd", "numpadsubtract", "numpadmultiply", "numpaddivide", "numpaddecimal", "numpadenter",
    "minus", "equals", "comma", "period", "slash", "backslash", "semicolon", "quote",
    "leftbracket", "rightbracket", "grave",
    "printscreen", "scrolllock", "pause", "menu",
};

bool is_modifier_key(const std::string& k) {
    for (const char* n : {"leftctrl", "rightctrl", "leftshift", "rightshift", "leftalt", "rightalt", "leftmeta", "rightmeta"})
        if (k == n) return true;
    return false;
}

bool is_key_name(const std::string& k) {
    if (is_letter_or_digit(k) || is_function_key(k) || is_numpad_digit(k)) return true;
    for (const char* n : kNamedKeys)
        if (k == n) return true;
    return false;
}

std::string key_alias(const std::string& k) {
    if (k == "esc") return "escape";
    if (k == "return") return "enter";
    if (k == "del") return "delete";
    return k;
}

unsigned modifier_bit(const std::string& tok) {
    if (tok == "ctrl" || tok == "control") return kModCtrl;
    if (tok == "shift") return kModShift;
    if (tok == "alt") return kModAlt;
    if (tok == "meta" || tok == "cmd" || tok == "win" || tok == "super") return kModMeta;
    return 0;
}

bool mouse_from_name(const std::string& n, int* button) {
    if (n == "left") { *button = 1; return true; }
    if (n == "right") { *button = 2; return true; }
    if (n == "middle") { *button = 3; return true; }
    if (n == "x1" || n == "back") { *button = 4; return true; }
    if (n == "x2" || n == "forward") { *button = 5; return true; }
    return false;
}

const char* mouse_name(int button) {
    switch (button) {
        case 1: return "left";
        case 2: return "right";
        case 3: return "middle";
        case 4: return "x1";
        case 5: return "x2";
        default: return nullptr;
    }
}

const char* meta_name() {
#if defined(__APPLE__)
    return "Cmd";
#elif defined(_WIN32)
    return "Win";
#else
    return "Super";
#endif
}

std::string key_label(const std::string& k) {
    if (is_letter_or_digit(k)) return std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(k[0]))));
    if (is_function_key(k)) return "F" + k.substr(1);
    if (is_numpad_digit(k)) return std::string("Numpad ") + k[6];

    if (k == "space") return "Space";
    if (k == "enter") return "Enter";
    if (k == "tab") return "Tab";
    if (k == "escape") return "Escape";
    if (k == "backspace") return "Backspace";
    if (k == "capslock") return "Caps Lock";
    if (k == "left") return "Left";
    if (k == "right") return "Right";
    if (k == "up") return "Up";
    if (k == "down") return "Down";
    if (k == "home") return "Home";
    if (k == "end") return "End";
    if (k == "pageup") return "Page Up";
    if (k == "pagedown") return "Page Down";
    if (k == "insert") return "Insert";
    if (k == "delete") return "Delete";
    if (k == "leftctrl") return "Left Ctrl";
    if (k == "rightctrl") return "Right Ctrl";
    if (k == "leftshift") return "Left Shift";
    if (k == "rightshift") return "Right Shift";
    if (k == "leftalt") return "Left Alt";
    if (k == "rightalt") return "Right Alt";
    if (k == "leftmeta") return std::string("Left ") + meta_name();
    if (k == "rightmeta") return std::string("Right ") + meta_name();
    if (k == "numpadadd") return "Numpad +";
    if (k == "numpadsubtract") return "Numpad -";
    if (k == "numpadmultiply") return "Numpad *";
    if (k == "numpaddivide") return "Numpad /";
    if (k == "numpaddecimal") return "Numpad .";
    if (k == "numpadenter") return "Numpad Enter";
    if (k == "minus") return "-";
    if (k == "equals") return "=";
    if (k == "comma") return ",";
    if (k == "period") return ".";
    if (k == "slash") return "/";
    if (k == "backslash") return "\\";
    if (k == "semicolon") return ";";
    if (k == "quote") return "'";
    if (k == "leftbracket") return "[";
    if (k == "rightbracket") return "]";
    if (k == "grave") return "`";
    if (k == "printscreen") return "Print Screen";
    if (k == "scrolllock") return "Scroll Lock";
    if (k == "pause") return "Pause";
    if (k == "menu") return "Menu";
    return {};
}

std::string modifiers_serialized(unsigned mods) {
    std::string r;
    if (mods & kModCtrl) r += "ctrl+";
    if (mods & kModShift) r += "shift+";
    if (mods & kModAlt) r += "alt+";
    if (mods & kModMeta) r += "meta+";
    return r;
}

std::string modifiers_described(unsigned mods) {
    std::string r;
    if (mods & kModCtrl) r += "Ctrl+";
    if (mods & kModShift) r += "Shift+";
    if (mods & kModAlt) r += "Alt+";
    if (mods & kModMeta) r += std::string(meta_name()) + "+";
    return r;
}

}  // namespace

bool Binding::parse(const std::string& s, Binding* out) {
    std::string t = lower_copy(trim_copy(s));
    if (t.empty()) return false;

    Binding b;
    if (t.rfind("mouse:", 0) == 0) {
        std::string n = trim_copy(t.substr(6));
        int btn = 0;
        if (!mouse_from_name(n, &btn)) return false;
        b.kind = Kind::Mouse;
        b.mouse_button = btn;
        b.modifiers = 0;
    } else if (t.rfind("key:", 0) == 0) {
        std::string rest = t.substr(4);
        std::vector<std::string> parts;
        size_t start = 0;
        while (true) {
            size_t p = rest.find('+', start);
            parts.push_back(trim_copy(rest.substr(start, p == std::string::npos ? std::string::npos : p - start)));
            if (p == std::string::npos) break;
            start = p + 1;
        }
        for (const auto& part : parts)
            if (part.empty()) return false;

        std::string key = key_alias(parts.back());
        if (!is_key_name(key)) return false;
        unsigned mods = 0;
        for (size_t i = 0; i + 1 < parts.size(); ++i) {
            unsigned bit = modifier_bit(parts[i]);
            if (!bit || (mods & bit)) return false;  // unknown or duplicate modifier
            mods |= bit;
        }
        if (is_modifier_key(key) && mods != 0) return false;  // modifiers are not used when the key is a modifier
        b.kind = Kind::Key;
        b.key = key;
        b.modifiers = mods;
    } else {
        return false;
    }

    if (out) *out = b;
    return true;
}

std::string Binding::to_string() const {
    if (kind == Kind::Mouse) {
        const char* n = mouse_name(mouse_button);
        return n ? std::string("mouse:") + n : std::string();
    }
    if (kind == Kind::Key) {
        if (!is_key_name(key)) return {};
        if (is_modifier_key(key) && modifiers != 0) return {};
        return "key:" + modifiers_serialized(modifiers) + key;
    }
    return {};
}

std::vector<Binding> Binding::parse_list(const std::string& s) {
    std::vector<Binding> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t p = s.find('|', start);
        std::string part = s.substr(start, p == std::string::npos ? std::string::npos : p - start);
        Binding b;
        if (parse(part, &b)) out.push_back(b);
        if (p == std::string::npos) break;
        start = p + 1;
    }
    return out;
}

std::string Binding::list_to_string(const std::vector<Binding>& list) {
    std::string out;
    for (const auto& b : list) {
        std::string one = b.to_string();
        if (one.empty()) continue;
        if (!out.empty()) out += '|';
        out += one;
    }
    return out;
}

std::string Binding::describe() const {
    if (kind == Kind::Mouse) {
        switch (mouse_button) {
            case 1: return "Left click";
            case 2: return "Right click";
            case 3: return "Middle click";
            case 4: return "Mouse 4 (Back)";
            case 5: return "Mouse 5 (Forward)";
            default: return {};
        }
    }
    if (kind == Kind::Key) {
        if (!is_key_name(key)) return {};
        std::string label = key_label(key);
        if (label.empty()) return {};
        return modifiers_described(modifiers) + label;
    }
    return {};
}

bool Binding::operator==(const Binding& o) const {
    return kind == o.kind && mouse_button == o.mouse_button && key == o.key && modifiers == o.modifiers;
}

bool is_risky_mouse(int mouse_button) { return mouse_button == 1 || mouse_button == 2; }

std::string binding_warning(const Binding& b) {
    if (b.kind == Binding::Kind::Mouse && is_risky_mouse(b.mouse_button))
        return "This would trigger on every click";
    return {};
}

}  // namespace vc::platform
