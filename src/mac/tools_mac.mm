// macOS key and application-name tables (pure; in vc::tools::uniximpl so tests can link them). Windows, apps and input
// are in desktop_mac.mm; volume, media keys and lock in system_mac.mm.
#include <ApplicationServices/ApplicationServices.h>

#include <map>

#include "posix/tools_unix_common.h"
#include "util.h"

namespace vc::tools::uniximpl {

std::string mac_app_alias(const std::string& name) {
    static const std::map<std::string, std::string> m = {
        {"safari", "Safari"}, {"chrome", "Google Chrome"}, {"google chrome", "Google Chrome"}, {"firefox", "Firefox"},
        {"terminal", "Terminal"}, {"iterm", "iTerm"}, {"calculator", "Calculator"}, {"calc", "Calculator"},
        {"notes", "Notes"}, {"finder", "Finder"}, {"files", "Finder"}, {"mail", "Mail"}, {"messages", "Messages"},
        {"spotify", "Spotify"}, {"discord", "Discord"}, {"steam", "Steam"}, {"slack", "Slack"},
        {"vs code", "Visual Studio Code"}, {"vscode", "Visual Studio Code"}, {"visual studio code", "Visual Studio Code"},
        {"code", "Visual Studio Code"}, {"music", "Music"}, {"photos", "Photos"}, {"maps", "Maps"},
        {"preview", "Preview"}, {"textedit", "TextEdit"}, {"calendar", "Calendar"}, {"reminders", "Reminders"},
        {"activity monitor", "Activity Monitor"}, {"system settings", "System Settings"},
        {"system preferences", "System Settings"}, {"app store", "App Store"}, {"facetime", "FaceTime"},
        {"zoom", "zoom.us"}, {"word", "Microsoft Word"}, {"excel", "Microsoft Excel"},
        {"powerpoint", "Microsoft PowerPoint"}, {"outlook", "Microsoft Outlook"}, {"edge", "Microsoft Edge"},
        {"microsoft edge", "Microsoft Edge"},
    };
    auto it = m.find(to_lower(trim(name)));
    return it == m.end() ? std::string() : it->second;
}

int mac_keycode_for(const std::string& key, uint32_t* flags) {
    if (flags) *flags = 0;
    static const std::map<std::string, int> named = {
        {"a", 0}, {"s", 1}, {"d", 2}, {"f", 3}, {"h", 4}, {"g", 5}, {"z", 6}, {"x", 7}, {"c", 8}, {"v", 9},
        {"b", 11}, {"q", 12}, {"w", 13}, {"e", 14}, {"r", 15}, {"y", 16}, {"t", 17}, {"1", 18}, {"2", 19},
        {"3", 20}, {"4", 21}, {"6", 22}, {"5", 23}, {"=", 24}, {"9", 25}, {"7", 26}, {"-", 27}, {"8", 28},
        {"0", 29}, {"]", 30}, {"o", 31}, {"u", 32}, {"[", 33}, {"i", 34}, {"p", 35}, {"enter", 36},
        {"l", 37}, {"j", 38}, {"'", 39}, {"k", 40}, {";", 41}, {"\\", 42}, {",", 43}, {"/", 44}, {"n", 45},
        {"m", 46}, {".", 47}, {"tab", 48}, {"space", 49}, {"`", 50}, {"backspace", 51}, {"escape", 53},
        {"f1", 122}, {"f2", 120}, {"f3", 99}, {"f4", 118}, {"f5", 96}, {"f6", 97}, {"f7", 98}, {"f8", 100},
        {"f9", 101}, {"f10", 109}, {"f11", 103}, {"f12", 111}, {"f13", 105}, {"f14", 107}, {"f15", 113},
        {"f16", 106}, {"f17", 64}, {"f18", 79}, {"f19", 80}, {"f20", 90}, {"home", 115}, {"pageup", 116},
        {"delete", 117}, {"end", 119}, {"pagedown", 121}, {"left", 123}, {"right", 124}, {"down", 125}, {"up", 126},
        // Canonical binding key names (docs/XPLAT_ARCHITECTURE.md) for punctuation.
        {"minus", 27}, {"equals", 24}, {"plus", 24}, {"comma", 43}, {"period", 47}, {"slash", 44},
        {"backslash", 42}, {"semicolon", 41}, {"quote", 39}, {"leftbracket", 33}, {"rightbracket", 30}, {"grave", 50},
    };
    auto it = named.find(key);
    if (it != named.end()) return it->second;
    static const std::map<char, std::pair<int, uint32_t>> shifted = {
        {'!', {18, kCGEventFlagMaskShift}}, {'@', {19, kCGEventFlagMaskShift}}, {'#', {20, kCGEventFlagMaskShift}},
        {'$', {21, kCGEventFlagMaskShift}}, {'%', {23, kCGEventFlagMaskShift}}, {'^', {22, kCGEventFlagMaskShift}},
        {'&', {28, kCGEventFlagMaskShift}}, {'*', {28, kCGEventFlagMaskShift}}, {'(', {25, kCGEventFlagMaskShift}},
        {')', {29, kCGEventFlagMaskShift}}, {'_', {27, kCGEventFlagMaskShift}}, {'+', {24, kCGEventFlagMaskShift}},
        {'{', {33, kCGEventFlagMaskShift}}, {'}', {30, kCGEventFlagMaskShift}}, {'|', {42, kCGEventFlagMaskShift}},
        {':', {41, kCGEventFlagMaskShift}}, {'"', {39, kCGEventFlagMaskShift}}, {'<', {43, kCGEventFlagMaskShift}},
        {'>', {47, kCGEventFlagMaskShift}}, {'?', {44, kCGEventFlagMaskShift}}, {'~', {50, kCGEventFlagMaskShift}},
    };
    if (key == "printscreen") {
        if (flags) *flags = kCGEventFlagMaskCommand | kCGEventFlagMaskShift;
        return 20;
    }
    if (key.size() == 1) {
        if (key[0] >= 'A' && key[0] <= 'Z') {
            if (flags) *flags = kCGEventFlagMaskShift;
            return mac_keycode_for(std::string(1, (char)(key[0] - 'A' + 'a')), nullptr);
        }
        auto s = shifted.find(key[0]);
        if (s != shifted.end()) {
            if (flags) *flags = s->second.second;
            return s->second.first;
        }
    }
    return -1;
}

int mac_media_key_for(const std::string& action) {
    if (action == "play_pause") return 16;  // NX_KEYTYPE_PLAY
    if (action == "next") return 17;        // NX_KEYTYPE_NEXT
    if (action == "previous") return 18;    // NX_KEYTYPE_PREVIOUS
    return -1;                              // NX has no stop key
}

void mac_scroll_values(const ScrollSpec& s, int32_t* vertical, int32_t* horizontal) {
    *vertical = 0;
    *horizontal = 0;
    if (s.direction == "up") *vertical = s.amount;
    else if (s.direction == "down") *vertical = -s.amount;
    else if (s.direction == "right") *horizontal = s.amount;
    else if (s.direction == "left") *horizontal = -s.amount;
}

}  // namespace vc::tools::uniximpl
