// macOS built-in tools (A11 tools-unix): apps/windows (osascript + System Events), volume/mute/media keys,
// CGEventPost input, lock screen. Pure builders/parsers are in namespace vc::tools::uniximpl so tests can link them.
#include <ApplicationServices/ApplicationServices.h>
#include <libproc.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <unistd.h>

#include "mac/typist_mac.h"
#include "platform/process.h"
#include "posix/tools_unix_common.h"
#include "tools/builtin.h"
#include "tools/input_guard.h"
#include "util.h"

namespace vc::tools {
namespace {
using namespace uniximpl;

const char* kListWindowsScript =
    "tell application \"System Events\"\n"
    "  set out to \"\"\n"
    "  repeat with p in (every application process whose visible is true)\n"
    "    set pn to name of p\n"
    "    try\n"
    "      repeat with w in (every window of p)\n"
    "        set wn to name of w as text\n"
    "        if wn is not \"\" then set out to out & pn & tab & wn & linefeed\n"
    "      end repeat\n"
    "    end try\n"
    "  end repeat\n"
    "  return out\n"
    "end tell";

const char* kFocusWindowScript =
    "on run argv\n"
    "  set pp to item 1 of argv\n"
    "  set tt to item 2 of argv\n"
    "  tell application \"System Events\"\n"
    "    repeat with p in (every application process whose name is pp)\n"
    "      repeat with w in (every window of p)\n"
    "        if (name of w as text) is tt then\n"
    "          set frontmost of p to true\n"
    "          try\n"
    "            perform action \"AXRaise\" of w\n"
    "          end try\n"
    "          return \"ok\"\n"
    "        end if\n"
    "      end repeat\n"
    "    end repeat\n"
    "  end tell\n"
    "  return \"none\"\n"
    "end run";

const char* kWindowActionScript =
    "on run argv\n"
    "  set pp to item 1 of argv\n"
    "  set tt to item 2 of argv\n"
    "  set act to item 3 of argv\n"
    "  tell application \"System Events\"\n"
    "    repeat with p in (every application process whose name is pp)\n"
    "      repeat with w in (every window of p)\n"
    "        if (name of w as text) is tt then\n"
    "          if act is \"minimize\" then\n"
    "            set value of attribute \"AXMinimized\" of w to true\n"
    "          else if act is \"restore\" then\n"
    "            set value of attribute \"AXMinimized\" of w to false\n"
    "            try\n"
    "              perform action \"AXRaise\" of w\n"
    "            end try\n"
    "          else if act is \"maximize\" then\n"
    "            set value of attribute \"AXMinimized\" of w to false\n"
    "            try\n"
    "              click (first button of w whose subrole is \"AXZoomButton\")\n"
    "            end try\n"
    "          else if act is \"snap_left\" or act is \"snap_right\" then\n"
    "            set sb to {0, 0, 1440, 900}\n"
    "            try\n"
    "              tell application \"Finder\" to set sb to (bounds of window of desktop)\n"
    "            end try\n"
    "            set x1 to item 1 of sb\n"
    "            set y1 to item 2 of sb\n"
    "            set x2 to item 3 of sb\n"
    "            set y2 to item 4 of sb\n"
    "            set halfw to ((x2 - x1) / 2) as integer\n"
    "            set value of attribute \"AXMinimized\" of w to false\n"
    "            set topy to y1 + 25\n"
    "            if act is \"snap_left\" then\n"
    "              set position of w to {x1, topy}\n"
    "            else\n"
    "              set position of w to {x1 + halfw, topy}\n"
    "            end if\n"
    "            set size of w to {halfw, (y2 - y1) - 25}\n"
    "          end if\n"
    "          return \"ok\"\n"
    "        end if\n"
    "      end repeat\n"
    "    end repeat\n"
    "  end tell\n"
    "  return \"none\"\n"
    "end run";

const char* kCloseWindowScript =
    "on run argv\n"
    "  set pp to item 1 of argv\n"
    "  set tt to item 2 of argv\n"
    "  tell application \"System Events\"\n"
    "    repeat with p in (every application process whose name is pp)\n"
    "      repeat with w in (every window of p)\n"
    "        if (name of w as text) is tt then\n"
    "          try\n"
    "            click button 1 of w\n"
    "          on error\n"
    "            try\n"
    "              perform action \"AXPress\" of (first button of w whose subrole is \"AXCloseButton\")\n"
    "            end try\n"
    "          end try\n"
    "          return \"ok\"\n"
    "        end if\n"
    "      end repeat\n"
    "    end repeat\n"
    "  end tell\n"
    "  return \"none\"\n"
    "end run";

const char* kFrontWindowScript =
    "tell application \"System Events\"\n"
    "  set p to first application process whose frontmost is true\n"
    "  return (name of p) & tab & (name of front window of p as text)\n"
    "end tell";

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

std::vector<WindowEntry> list_mac_windows() {
    std::string out;
    if (!osascript_ok({kListWindowsScript}, &out)) return {};
    return uniximpl::parse_mac_window_list(out);
}

bool mac_accessibility_ok() { return AXIsProcessTrusted(); }

const char* kAccessibilityError =
    "Error: Accessibility permission is required (System Settings > Privacy & Security > Accessibility)";

void post_key(CGEventSourceRef src, CGKeyCode code, bool down, CGEventFlags flags) {
    CGEventRef ev = CGEventCreateKeyboardEvent(src, code, down);
    if (!ev) return;
    if (flags) CGEventSetFlags(ev, flags);
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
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

Argv build_mac_open_app_argv(const std::string& app) { return {"open", "-a", app}; }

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

std::vector<WindowEntry> parse_mac_window_list(const std::string& out) {
    std::vector<WindowEntry> res;
    std::string line;
    size_t pos = 0;
    while (pos <= out.size()) {
        auto nl = out.find('\n', pos);
        line = out.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? out.size() + 1 : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        WindowEntry w;
        w.process = trim(line.substr(0, tab));
        w.title = trim(line.substr(tab + 1));
        if (w.process.empty() || w.title.empty()) continue;
        res.push_back(w);
    }
    return res;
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

}  // namespace uniximpl

namespace {

std::string active_window_script(std::string* proc_out) {
    std::string out;
    if (!osascript_ok({kFrontWindowScript}, &out)) return "";
    out = trim_nl(out);
    auto tab = out.find('\t');
    if (tab == std::string::npos) return "";
    *proc_out = out.substr(0, tab);
    return out.substr(tab + 1);
}

}  // namespace

namespace uniximpl {
void register_unix_app_tools(Registry& r) {
    r.add({"open_app", "Launch an application by name (e.g. Safari, Notes, Calculator, Chrome, Spotify).",
           schema_object({{"name", prop_string("Application name")}}, {"name"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::string name = trim(a.value("name", ""));
               if (name.empty()) return "Error: no app name given";
               if (name[0] == '-') return "Error: invalid app name";
               std::string alias = mac_app_alias(name);
               if (!alias.empty() && run(build_mac_open_app_argv(alias)).ok()) return "Opened " + name;
               if (run(build_mac_open_app_argv(name)).ok()) return "Opened " + name;
               // Try the capitalized form ("notes" -> "Notes").
               std::string cap = to_lower(name);
               if (!cap.empty()) cap[0] = (char)std::toupper((unsigned char)cap[0]);
               if (cap != name && run(build_mac_open_app_argv(cap)).ok()) return "Opened " + name;
               return "Could not find an app named '" + name + "'";
           },
           nullptr});

    r.add({"list_windows", "List the open application windows (title and program).", schema_object(json::object()),
           Tier::Safe,
           [](const json&) -> std::string {
               std::string out;
               if (!osascript_ok({kListWindowsScript}, &out))
                   return "Error: could not list windows (System Events needs Accessibility/Automation permission)";
               return format_window_list(parse_mac_window_list(out));
           },
           nullptr});

    r.add({"focus_window", "Bring a window to the foreground by (part of) its title or program name.",
           schema_object({{"title", prop_string("Part of the window title or the program name, e.g. 'chrome'")}}, {"title"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string query = a.value("title", "");
               auto ws = list_mac_windows();
               int idx = find_window_index(ws, query);
               if (idx < 0) return "No window matching '" + query + "'";
               std::string out;
               bool ok = osascript_ok({kFocusWindowScript, ws[idx].process, ws[idx].title}, &out);
               if (!ok || trim(out) != "ok") return "Error: could not focus the window (Accessibility permission?)";
               return "Focused: " + clip_str(ws[idx].title, 60);
           },
           nullptr});

    r.add({"window_action",
           "Minimize, maximize, restore or snap a window to the left/right half of the screen. Defaults to the active window.",
           schema_object({{"action", prop_enum("What to do", {"minimize", "maximize", "restore", "snap_left", "snap_right"})},
                          {"title", prop_string("Optional part of the window title; omit for the active window")}},
                         {"action"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string act = a.value("action", "");
               if (act != "minimize" && act != "maximize" && act != "restore" && act != "snap_left" && act != "snap_right")
                   return "Unknown action '" + act + "'";
               std::string title = a.value("title", "");
               WindowEntry target;
               if (!title.empty()) {
                   auto ws = list_mac_windows();
                   int idx = find_window_index(ws, title);
                   if (idx < 0) return "No window found";
                   target = ws[idx];
               } else {
                   target.title = active_window_script(&target.process);
                   if (target.title.empty() || target.process.empty()) return "No window found";
               }
               std::string out;
               bool ok = osascript_ok({kWindowActionScript, target.process, target.title, act}, &out);
               if (!ok || trim(out) != "ok") return "Error: window action failed (Accessibility permission?)";
               return "Done: " + act + " " + clip_str(target.title, 50);
           },
           nullptr});

    r.add({"close_app", "Close an application's windows by title or program name (asks the app to close normally).",
           schema_object({{"name", prop_string("Window title fragment or program name, e.g. 'Notes'")}}, {"name"}),
           Tier::Moderate,
           [](const json& a) -> std::string {
               std::string name = trim(a.value("name", ""));
               if (name.empty()) {
                   bool ok = osascript_ok({"tell application \"System Events\" to keystroke \"w\" using command down"});
                   return ok ? "Closed the active window" : "Error: could not close the active window (Accessibility permission?)";
               }
               auto ws = matching_windows(list_mac_windows(), name);
               if (ws.empty()) return "No open window matches '" + name + "'";
               int ok_count = 0;
               for (auto& w : ws) {
                   std::string out;
                   if (osascript_ok({kCloseWindowScript, w.process, w.title}, &out) && trim(out) == "ok") ++ok_count;
               }
               if (ok_count == 0) return "Error: could not close windows of '" + name + "' (Accessibility permission?)";
               return "Asked " + std::to_string(ok_count) + " window(s) of '" + name + "' to close";
           },
           nullptr});
}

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

// ---- what is in front (for the input guard), through the Accessibility API --------------------------------------
namespace {

// Owned; null when the attribute is missing.
CFTypeRef ax_get(CFTypeRef element, CFStringRef attribute) {
    CFTypeRef v = nullptr;
    if (!element || AXUIElementCopyAttributeValue((AXUIElementRef)element, attribute, &v) != kAXErrorSuccess) return nullptr;
    return v;
}

std::string ax_string(CFTypeRef element, CFStringRef attribute) {
    CFTypeRef v = ax_get(element, attribute);
    std::string out;
    if (v && CFGetTypeID(v) == CFStringGetTypeID()) {
        char buf[1024];
        if (CFStringGetCString((CFStringRef)v, buf, sizeof(buf), kCFStringEncodingUTF8)) out = buf;
    }
    if (v) CFRelease(v);
    return out;
}

// The fixed text of a dialog or sheet (what its default button answers).
void ax_static_text(CFTypeRef element, int depth, std::string& out) {
    if (depth > 4 || out.size() > 1000) return;
    if (ax_string(element, kAXRoleAttribute) == "AXStaticText") out += ax_string(element, kAXValueAttribute) + "\n";
    CFTypeRef kids = ax_get(element, kAXChildrenAttribute);
    if (kids && CFGetTypeID(kids) == CFArrayGetTypeID()) {
        CFArrayRef a = (CFArrayRef)kids;
        for (CFIndex i = 0; i < CFArrayGetCount(a) && i < 50; ++i) ax_static_text(CFArrayGetValueAtIndex(a, i), depth + 1, out);
    }
    if (kids) CFRelease(kids);
}

std::string mac_role(const std::string& ax, const std::string& process) {
    if (ax == "AXTextField") return "textbox";
    if (ax == "AXTextArea") {  // chat apps send on Enter; only known editors count as documents
        std::string p = to_lower(process);
        for (const char* editor : {"textedit", "pages", "notes", "microsoft word", "code", "electron", "xcode"})
            if (p == editor) return "document";
        return "textbox";
    }
    if (ax == "AXWebArea") return "document";
    if (ax == "AXComboBox") return "dropdown";
    if (ax == "AXButton") return "button";
    if (ax == "AXLink") return "link";
    if (ax == "AXCheckBox") return "checkbox";
    if (ax == "AXRadioButton") return "radio";
    if (ax == "AXMenuItem") return "menuitem";
    if (ax == "AXRow" || ax == "AXOutline" || ax == "AXTable" || ax == "AXList") return "row";
    return "element";
}

app::InputContext look_at_front() {
    app::InputContext c;
    c.password = vc::dictation::mac_focus_is_password();
    AXUIElementRef system = AXUIElementCreateSystemWide();
    CFTypeRef appl = ax_get(system, kAXFocusedApplicationAttribute);
    if (appl) {
        pid_t pid = 0;
        if (AXUIElementGetPid((AXUIElementRef)appl, &pid) == kAXErrorSuccess) {
            char name[256] = {};
            proc_name(pid, name, sizeof(name));
            c.process = name;
            c.window = (unsigned long long)pid;
            c.own_window = pid == getpid();
        }
        CFTypeRef win = ax_get(appl, kAXFocusedWindowAttribute);
        if (win) {
            c.title = ax_string(win, kAXTitleAttribute);
            std::string sub = ax_string(win, kAXSubroleAttribute);
            if (sub == "AXDialog" || sub == "AXSystemDialog" || ax_string(win, kAXRoleAttribute) == "AXSheet")
                ax_static_text(win, 0, c.dialog_text);
            CFRelease(win);
        }
        CFRelease(appl);
    }
    CFTypeRef el = ax_get(system, kAXFocusedUIElementAttribute);
    if (el) {
        c.role = mac_role(ax_string(el, kAXRoleAttribute), c.process);
        c.name = ax_string(el, kAXTitleAttribute);
        if (c.name.empty()) c.name = ax_string(el, kAXDescriptionAttribute);
        if (c.name.empty()) c.name = ax_string(el, CFSTR("AXPlaceholderValue"));
        CFRelease(el);
    }
    CFRelease(system);
    return c;
}

void restore_front(const app::InputContext& c) {
    if (!c.window) return;
    AXUIElementRef appl = AXUIElementCreateApplication((pid_t)c.window);
    AXUIElementSetAttributeValue(appl, kAXFrontmostAttribute, kCFBooleanTrue);
    CFRelease(appl);
    usleep(200000);
}

}  // namespace

void register_unix_input_tools(Registry& r) {
    const InputProbe probe{look_at_front, restore_front};
    r.add(guard_input({"type_text", "Type text into the active window as if typed on the keyboard. Newlines press Enter.",
           schema_object({{"text", prop_string("The text to type")}}, {"text"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::string text = a.value("text", "");
               std::wstring w = widen(text);
               if (w.empty()) return "Error: nothing to type";
               if (w.size() > 2000) return "Error: text too long (max 2000 characters)";
               if (!mac_accessibility_ok()) return kAccessibilityError;
               CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
               int sent = 0;
               for (size_t i = 0; i < w.size(); ++i) {
                   uint32_t cp = (uint32_t)w[i];
                   if (cp == '\r') continue;
                   if (cp == '\n') {
                       post_key(src, 36, true, 0);
                       post_key(src, 36, false, 0);
                       ++sent;
                   } else {
                       UniChar units[2];
                       UniCharCount n = 1;
                       if (cp >= 0x10000) {
                           cp -= 0x10000;
                           units[0] = (UniChar)(0xD800 + (cp >> 10));
                           units[1] = (UniChar)(0xDC00 + (cp & 0x3FF));
                           n = 2;
                       } else {
                           units[0] = (UniChar)cp;
                       }
                       for (int down = 1; down >= 0; --down) {
                           CGEventRef ev = CGEventCreateKeyboardEvent(src, 0, down == 1);
                           if (!ev) continue;
                           CGEventKeyboardSetUnicodeString(ev, n, units);
                           CGEventPost(kCGHIDEventTap, ev);
                           CFRelease(ev);
                       }
                       ++sent;
                   }
                   if (sent % 40 == 0) usleep(15000);
               }
               if (src) CFRelease(src);
               return "Typed " + std::to_string(w.size()) + " characters";
           },
           nullptr}, "text", true, probe));

    r.add(guard_input({"press_hotkey", "Press a keyboard shortcut or key, e.g. 'ctrl+s', 'alt+tab', 'win+d', 'ctrl+shift+t', 'enter', 'f5'.",
           schema_object({{"keys", prop_string("Keys joined with '+', e.g. ctrl+c")}}, {"keys"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::string spec = to_lower(a.value("keys", ""));
               Hotkey h = parse_hotkey(spec);
               if (!h.error.empty()) return h.error;
               uint32_t flags = 0;
               CGKeyCode key = 0;
               if (!h.key.empty()) {
                   int k = mac_keycode_for(h.key, &flags);
                   if (k < 0) return "Error: unknown key '" + h.key + "'";
                   key = (CGKeyCode)k;
               }
               if (!mac_accessibility_ok()) return kAccessibilityError;
               static const std::map<std::string, std::pair<CGKeyCode, CGEventFlags>> mods = {
                   {"ctrl", {59, kCGEventFlagMaskControl}}, {"shift", {56, kCGEventFlagMaskShift}},
                   {"alt", {58, kCGEventFlagMaskAlternate}}, {"meta", {55, kCGEventFlagMaskCommand}},
               };
               CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
               CGEventFlags all = (CGEventFlags)flags;
               for (auto& m : h.mods) all |= mods.at(m).second;
               for (auto& m : h.mods) post_key(src, mods.at(m).first, true, all);
               if (!h.key.empty()) {
                   post_key(src, key, true, all);
                   post_key(src, key, false, all);
               }
               for (auto it = h.mods.rbegin(); it != h.mods.rend(); ++it) post_key(src, mods.at(*it).first, false, 0);
               if (src) CFRelease(src);
               return "Pressed " + spec;
           },
           nullptr}, "keys", false, probe));

    r.add({"scroll", "Scroll the mouse wheel in the active window.",
           schema_object({{"direction", prop_enum("Scroll direction", {"up", "down", "left", "right"})},
                          {"amount", prop_int("Number of wheel notches (default 3)")}},
                         {"direction"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               ScrollSpec s = parse_scroll(a);
               if (!mac_accessibility_ok()) return kAccessibilityError;
               int32_t v = 0, h = 0;
               mac_scroll_values(s, &v, &h);
               CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
               CGEventRef ev = CGEventCreateScrollWheelEvent(src, kCGScrollEventUnitLine, 2, v, h);
               if (ev) {
                   CGEventPost(kCGHIDEventTap, ev);
                   CFRelease(ev);
               }
               if (src) CFRelease(src);
               return "Scrolled " + s.direction + " " + std::to_string(s.amount);
           },
           nullptr});
}
}  // namespace uniximpl

}  // namespace vc::tools
