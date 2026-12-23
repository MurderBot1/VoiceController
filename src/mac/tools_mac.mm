// macOS built-in tools (A11 tools-unix): volume/mute/media keys and lock screen, plus the key tables used by
// desktop_mac.mm (which has windows, apps and input). Pure builders/parsers are in namespace vc::tools::uniximpl so tests can link them.
#include <ApplicationServices/ApplicationServices.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <unistd.h>

#include "platform/process.h"
#include "posix/tools_unix_common.h"
#include "tools/builtin.h"
#include "util.h"

namespace vc::tools {
namespace {
using namespace uniximpl;

bool osascript_ok(std::vector<std::string> args, std::string* out = nullptr) {
    Argv argv = {"osascript"};
    for (auto& a : args) {
        argv.push_back("-e");
        argv.push_back(a);
    }
    auto r = run(argv, {}, 8000);
    if (out) *out = r.output;
    return r.ok();
}

void post_media_key(int nx_key) {
    // System-defined event (NX_SYSDEFINED = 14): field 14 holds data1 = (nx_key << 16) | (state << 8), where
    // state 0xA is key-down and 0xB is key-up. (Same encoding as IOKit's NX_KEYTYPE_* media key events.)
    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!src) src = CGEventSourceCreate(kCGEventSourceStateCombinedSessionState);
    if (!src) return;
    for (int down = 1; down >= 0; --down) {
        CGEventRef ev = CGEventCreate(src);
        if (!ev) continue;
        CGEventSetType(ev, (CGEventType)14);
        int64_t data1 = ((int64_t)nx_key << 16) | ((down ? 0xA : 0xB) << 8);
        CGEventSetIntegerValueField(ev, (CGEventField)14, data1);
        CGEventPost(kCGHIDEventTap, ev);
        CFRelease(ev);
        usleep(20000);
    }
    CFRelease(src);
}

}  // namespace

namespace uniximpl {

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

Argv build_mac_set_volume_argv(int percent) {
    int p = std::clamp(percent, 0, 100);
    Argv a = {"osascript", "-e", "set volume output volume " + std::to_string(p)};
    if (p > 0) {
        a.push_back("-e");
        a.push_back("set volume output muted false");
    }
    return a;
}

Argv build_mac_set_mute_argv(bool mute) {
    return {"osascript", "-e", std::string("set volume output muted ") + (mute ? "true" : "false")};
}

Argv build_mac_lock_argv() { return {"pmset", "displaysleepnow"}; }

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

}  // namespace uniximpl

namespace uniximpl {
void register_unix_system_tools(Registry& r) {
    auto read_volume = []() -> VolumeState {
        std::string vol, mute;
        if (!osascript_ok({"output volume of (get volume settings)"}, &vol)) return {};
        osascript_ok({"output muted of (get volume settings)"}, &mute);
        return parse_mac_volume(vol, mute);
    };
    auto set_mute = [](bool mute) { return run(build_mac_set_mute_argv(mute)).ok(); };

    r.add({"get_volume", "Get the current system volume and mute state.", schema_object(json::object()), Tier::Safe,
           [read_volume](const json&) -> std::string {
               auto st = read_volume();
               return st.ok ? volume_status_text(st) : "Error: could not read the system volume";
           },
           nullptr});

    r.add({"set_volume",
           "Set the system volume to an absolute level (0-100) or change it relatively. Use `delta` for 'a bit louder/quieter' (e.g. +10 / -10).",
           schema_object({{"level", prop_int("Absolute volume 0-100")}, {"delta", prop_int("Relative change, -100 to 100")}}),
           Tier::Safe,
           [read_volume](const json& a) -> std::string {
               auto cur = read_volume();
               if (!cur.ok) return "Error: could not read the system volume";
               double target = cur.percent;
               if (a.contains("level") && a["level"].is_number()) target = a["level"].get<double>();
               else if (a.contains("delta") && a["delta"].is_number()) target += a["delta"].get<double>();
               else return "Error: give either level or delta";
               int t = (int)std::lround(std::clamp(target, 0.0, 100.0));
               if (!run(build_mac_set_volume_argv(t)).ok()) return "Error: could not set the system volume";
               VolumeState st = cur;
               st.percent = t;
               if (t > 0) st.muted = false;
               return volume_status_text(st);
           },
           nullptr});

    r.add({"toggle_mute", "Mute, unmute or toggle mute of the system audio.",
           schema_object({{"action", prop_enum("mute, unmute or toggle (default toggle)", {"mute", "unmute", "toggle"})}}),
           Tier::Safe,
           [read_volume, set_mute](const json& a) -> std::string {
               auto cur = read_volume();
               if (!cur.ok) return "Error: could not read the system volume";
               std::string act = a.value("action", "toggle");
               bool want = act == "mute" ? true : act == "unmute" ? false : !cur.muted;
               if (!set_mute(want)) return "Error: could not change mute";
               return want ? "Muted" : "Unmuted";
           },
           nullptr});

    r.add({"media_control", "Control media playback: play/pause, next track, previous track or stop.",
           schema_object({{"action", prop_enum("Playback action", {"play_pause", "next", "previous", "stop"})}}, {"action"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string act = a.value("action", "");
               if (act != "play_pause" && act != "next" && act != "previous" && act != "stop")
                   return "Unknown action '" + act + "'";
               int key = mac_media_key_for(act);
               if (key < 0) return "Error: the stop media key is not available on macOS";
               post_media_key(key);
               return "Sent " + act;
           },
           nullptr});

    r.add({"lock_screen", "Lock the macOS session (requires the user's confirmation).", schema_object(json::object()),
           Tier::Confirm,
           [](const json&) -> std::string {
               return run(build_mac_lock_argv()).ok() ? "Locked" : "Error: could not lock";
           },
           [](const json&) { return std::string("Lock this Mac"); }});
}
}  // namespace uniximpl

}  // namespace vc::tools
