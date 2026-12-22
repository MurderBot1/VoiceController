// Linux built-in tools (A11 tools-unix): apps/windows (gtk-launch/xdg desktop entries, wmctrl/xdotool/kdotool),
// volume (wpctl/pactl/amixer), media keys (playerctl/xdotool), lock screen, input via XTest with xdotool/wtype/ydotool
// fallbacks. Pure builders/parsers live in tools_unix_common; this file adds the X11/desktop specifics.
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#ifdef VC_HAVE_X11
#include <X11/Xlib.h>
#include <X11/keysym.h>
#ifdef VC_HAVE_XTEST
#include <X11/extensions/XTest.h>
#endif
#endif

#include "posix/tools_unix_common.h"
#include "tools/builtin.h"
#include "tools/input_guard.h"
#include "util.h"

namespace vc::tools {
namespace fs = std::filesystem;
namespace {
using namespace uniximpl;

std::string env_str(const char* k) {
    const char* v = std::getenv(k);
    return v ? std::string(v) : std::string();
}

std::string path_env() {
    std::string p = env_str("PATH");
    return p.empty() ? "/usr/local/bin:/usr/bin:/bin" : p;
}

bool valid_app_name(const std::string& n) { return !n.empty() && n[0] != '-' && n.find('\0') == std::string::npos; }

std::string slugify(const std::string& s) {
    std::string out;
    for (char c : to_lower(trim(s))) out += c == ' ' ? '-' : c;
    return out;
}

std::vector<std::string> app_dirs() {
    std::vector<std::string> dirs;
    auto push_data = [&](const std::string& data_dir) {
        if (data_dir.empty()) return;
        dirs.push_back(data_dir + "/applications");
        dirs.push_back(data_dir + "/flatpak/exports/share/applications");
    };
    std::string home = env_str("HOME");
    std::string xdg_home = env_str("XDG_DATA_HOME");
    push_data(xdg_home.empty() ? home + "/.local/share" : xdg_home);
    std::string xdg_dirs = env_str("XDG_DATA_DIRS");
    if (xdg_dirs.empty()) xdg_dirs = "/usr/local/share:/usr/share";
    std::stringstream ss(xdg_dirs);
    std::string d;
    while (std::getline(ss, d, ':')) {
        if (!d.empty()) push_data(d);
    }
    return dirs;
}

std::vector<std::string> collect_desktop_files() {
    std::vector<std::string> files;
    for (auto& dir : app_dirs()) {
        std::error_code ec;
        for (auto it = fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
             it != fs::directory_iterator(); it.increment(ec)) {
            if (ec) break;
            std::error_code ec2;
            if (it->is_regular_file(ec2) && to_lower(it->path().extension().string()) == ".desktop")
                files.push_back(it->path().string());
        }
    }
    return files;
}

std::vector<std::string> desktop_exec_from_file(const std::string& path) {
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("Exec=", 0) == 0) {
            auto tokens = split_desktop_exec(line.substr(5));
            // Skip a leading "env" and VAR=VALUE prefixes; run the real program with separate argv elements.
            size_t i = 0;
            if (i < tokens.size() && tokens[i] == "env") ++i;
            while (i < tokens.size() && tokens[i].find('=') != std::string::npos) ++i;
            if (i >= tokens.size()) return {};
            return std::vector<std::string>(tokens.begin() + i, tokens.end());
        }
    }
    return {};
}

// ---------------------------------------------------------------------------------------------------------------
// X11 helpers
// ---------------------------------------------------------------------------------------------------------------

#if defined(VC_HAVE_X11) && defined(VC_HAVE_XTEST)
Display* open_x_display() { return XOpenDisplay(nullptr); }

bool xtest_key(Display* dpy, KeySym sym, bool down) {
    KeyCode kc = XKeysymToKeycode(dpy, sym);
    if (!kc) return false;
    XTestFakeKeyEvent(dpy, kc, down ? True : False, 0);
    return true;
}
#endif

#if defined(VC_HAVE_X11) && defined(VC_HAVE_XTEST)
// Maps one Unicode code point to an X11 keysym name and whether Shift is needed (ASCII layout).
std::string x11_char_keysym(uint32_t cp, bool* shift) {
    *shift = false;
    if (cp >= 'a' && cp <= 'z') return std::string(1, (char)cp);
    if (cp >= 'A' && cp <= 'Z') {
        *shift = true;
        return std::string(1, (char)(cp - 'A' + 'a'));
    }
    if (cp >= '0' && cp <= '9') return std::string(1, (char)cp);
    if (cp == ' ') return "space";
    switch (cp) {
        case '!': *shift = true; return "1";
        case '@': *shift = true; return "2";
        case '#': *shift = true; return "3";
        case '$': *shift = true; return "4";
        case '%': *shift = true; return "5";
        case '^': *shift = true; return "6";
        case '&': *shift = true; return "7";
        case '*': *shift = true; return "8";
        case '(': *shift = true; return "9";
        case ')': *shift = true; return "0";
        case '_': *shift = true; return "minus";
        case '+': *shift = true; return "equal";
        case '{': *shift = true; return "bracketleft";
        case '}': *shift = true; return "bracketright";
        case '|': *shift = true; return "backslash";
        case ':': *shift = true; return "semicolon";
        case '"': *shift = true; return "apostrophe";
        case '<': *shift = true; return "comma";
        case '>': *shift = true; return "period";
        case '?': *shift = true; return "slash";
        case '~': *shift = true; return "grave";
        default: break;
    }
    return x11_keysym_for_key(std::string(1, (char)cp));
}
#endif  // VC_HAVE_X11 && VC_HAVE_XTEST

// ---------------------------------------------------------------------------------------------------------------
// Linux window helpers
// ---------------------------------------------------------------------------------------------------------------

bool have_x11_display() { return !env_str("DISPLAY").empty(); }

std::vector<WindowEntry> list_windows_linux(std::string* err) {
    if (!have_x11_display()) {
        *err = "Error: window listing needs an X11 session (or XWayland); Wayland does not expose a window list";
        return {};
    }
    if (!command_on_path("wmctrl")) {
        *err = "Error: install wmctrl to list windows on X11";
        return {};
    }
    auto r = run({"wmctrl", "-lp"}, {}, 5000);
    if (!r.ok()) {
        *err = "Error: wmctrl could not list windows";
        return {};
    }
    auto ws = parse_wmctrl_lp(r.output);
    std::vector<int> pids;
    for (auto& w : ws)
        if (w.pid > 0 && std::find(pids.begin(), pids.end(), w.pid) == pids.end()) pids.push_back(w.pid);
    if (!pids.empty()) {
        Argv argv = build_ps_comm(pids);
        if (!argv.empty()) {
            auto pr = run(argv, {}, 5000);
            auto names = parse_ps_comm(pr.output);
            for (auto& w : ws) {
                auto it = names.find(w.pid);
                if (it != names.end()) w.process = it->second;
            }
        }
    }
    return ws;
}

std::string active_window_id() {
    if (!have_x11_display()) return "";
    auto r = run({"xprop", "-root", "_NET_ACTIVE_WINDOW"}, {}, 4000);
    if (r.ok()) {
        std::string id = parse_xprop_active_window(r.output);
        if (!id.empty()) return id;
    }
    if (command_on_path("xdotool")) {
        auto x = run({"xdotool", "getactivewindow"}, {}, 4000);
        if (x.ok()) {
            char* end = nullptr;
            long v = std::strtol(trim(x.output).c_str(), &end, 10);
            if (end != trim(x.output).c_str() && v > 0) {
                char b[32];
                snprintf(b, sizeof(b), "0x%lx", (unsigned long)v);
                return b;
            }
        }
    }
    return "";
}

bool kdotool_active_id(std::string* id) {
    if (!command_on_path("kdotool")) return false;
    auto r = run({"kdotool", "getactivewindow"}, {}, 4000);
    if (!r.ok()) return false;
    *id = trim_nl(r.output);
    return !id->empty();
}

std::string kdotool_search(const std::string& title) {
    if (!command_on_path("kdotool")) return "";
    auto r = run({"kdotool", "search", "--name", title}, {}, 5000);
    if (!r.ok()) return "";
    std::istringstream ss(r.output);
    std::string id;
    if (!(ss >> id)) return "";
    return id;
}

// ---------------------------------------------------------------------------------------------------------------
// Volume helpers
// ---------------------------------------------------------------------------------------------------------------

VolumeBackend linux_volume_backend() {
    return choose_volume_backend(command_on_path("wpctl"), command_on_path("pactl"), command_on_path("amixer"));
}

VolumeState linux_read_volume(VolumeBackend b) {
    Argv get = build_volume_get(b);
    if (get.empty()) return {};
    auto r = run(get, {}, 5000);
    if (!r.ok()) return {};
    switch (b) {
        case VolumeBackend::Wpctl: return parse_wpctl_volume(r.output);
        case VolumeBackend::Pactl: {
            auto m = run(build_volume_get_mute(b), {}, 5000);
            return parse_pactl_volume(r.output, m.output);
        }
        case VolumeBackend::Amixer: return parse_amixer_volume(r.output);
        default: return {};
    }
}

const char* kNoVolumeTool = "Error: no volume tool found (install wpctl / pactl / amixer)";

}  // namespace

namespace uniximpl {
Argv build_linux_lock_argv(bool have_loginctl, bool have_xdg_screensaver) {
    if (have_loginctl) return {"loginctl", "lock-session"};
    if (have_xdg_screensaver) return {"xdg-screensaver", "lock"};
    return {};
}
}  // namespace uniximpl

namespace {

// Runs text typing through XTest on X11; returns an error string (empty on success).
std::string type_text_x11_native(const std::vector<uint32_t>& cps) {
#if defined(VC_HAVE_X11) && defined(VC_HAVE_XTEST)
    Display* dpy = open_x_display();
    if (!dpy) return "Error: cannot open the X display";
    KeyCode shift_kc = XKeysymToKeycode(dpy, XK_Shift_L);
    int sent = 0;
    for (uint32_t cp : cps) {
        if (cp == '\r') continue;
        if (cp == '\n') {
            KeyCode enter = XKeysymToKeycode(dpy, XK_Return);
            XTestFakeKeyEvent(dpy, enter, True, 0);
            XTestFakeKeyEvent(dpy, enter, False, 0);
        } else {
            bool shift = false;
            KeySym sym = NoSymbol;
            if (cp < 0x80) {
                std::string name = x11_char_keysym(cp, &shift);
                if (!name.empty()) sym = XStringToKeysym(name.c_str());
            } else {
                sym = (KeySym)(0x01000000u | cp);  // Unicode keysym
            }
            KeyCode kc = sym != NoSymbol ? XKeysymToKeycode(dpy, sym) : 0;
            if (!kc) continue;  // not representable in the current keymap
            bool shifted = shift && shift_kc;
            if (shifted) XTestFakeKeyEvent(dpy, shift_kc, True, 0);
            XTestFakeKeyEvent(dpy, kc, True, 0);
            XTestFakeKeyEvent(dpy, kc, False, 0);
            if (shifted) XTestFakeKeyEvent(dpy, shift_kc, False, 0);
        }
        XFlush(dpy);
        if (++sent % 20 == 0) usleep(10000);
    }
    XCloseDisplay(dpy);
    return "";
#else
    (void)cps;
    return "unavailable";
#endif
}

std::string type_text_x11_xdotool(const std::string& text) {
    if (!command_on_path("xdotool")) return "Error: install xdotool to type text on X11";
    auto r = run({"xdotool", "type", "--delay", "12", "--", text}, {}, 20000);
    return r.ok() ? "" : "Error: xdotool could not type the text";
}

std::string type_text_wayland(const std::string& text) {
    if (command_on_path("wtype")) {
        auto r = run({"wtype", "--", text}, {}, 20000);
        return r.ok() ? "" : "Error: wtype could not type the text";
    }
    if (command_on_path("ydotool")) {
        auto r = run({"ydotool", "type", "--", text}, {}, 20000);
        return r.ok() ? "" : "Error: ydotool could not type the text (is ydotoold running?)";
    }
    return "Error: typing on Wayland requires wtype or ydotool (install one of them)";
}

std::string send_hotkey_x11_native(const Hotkey& h) {
#if defined(VC_HAVE_X11) && defined(VC_HAVE_XTEST)
    Display* dpy = open_x_display();
    if (!dpy) return "Error: cannot open the X display";
    std::vector<KeyCode> mod_kc;
    for (auto& m : h.mods) {
        std::string sym = x11_modifier_keysym(m);
        KeyCode kc = sym.empty() ? 0 : XKeysymToKeycode(dpy, XStringToKeysym(sym.c_str()));
        if (!kc) { XCloseDisplay(dpy); return "Error: unsupported modifier '" + m + "'"; }
        mod_kc.push_back(kc);
    }
    KeyCode key_kc = 0;
    if (!h.key.empty()) {
        std::string sym = x11_keysym_for_key(h.key);
        key_kc = sym.empty() ? 0 : XKeysymToKeycode(dpy, XStringToKeysym(sym.c_str()));
        if (!key_kc) { XCloseDisplay(dpy); return "Error: unknown key '" + h.key + "'"; }
    }
    for (KeyCode kc : mod_kc) XTestFakeKeyEvent(dpy, kc, True, 0);
    if (key_kc) {
        XTestFakeKeyEvent(dpy, key_kc, True, 0);
        XTestFakeKeyEvent(dpy, key_kc, False, 0);
    }
    for (auto it = mod_kc.rbegin(); it != mod_kc.rend(); ++it) XTestFakeKeyEvent(dpy, *it, False, 0);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return "";
#else
    (void)h;
    return "unavailable";
#endif
}

std::string send_hotkey_wayland(const Hotkey& h) {
    if (!command_on_path("wtype")) return "Error: pressing hotkeys on Wayland requires wtype (install wtype)";
    Argv argv = {"wtype"};
    auto wtype_mod = [](const std::string& m) {
        if (m == "meta") return std::string("logo");
        return m;
    };
    for (auto& m : h.mods) {
        argv.push_back("-M");
        argv.push_back(wtype_mod(m));
    }
    if (!h.key.empty()) {
        std::string sym = x11_keysym_for_key(h.key);
        if (sym.empty()) return "Error: unknown key '" + h.key + "'";
        argv.push_back("-k");
        argv.push_back(sym);
    }
    for (auto it = h.mods.rbegin(); it != h.mods.rend(); ++it) {
        argv.push_back("-m");
        argv.push_back(wtype_mod(*it));
    }
    auto r = run(argv, {}, 5000);
    return r.ok() ? "" : "Error: wtype could not send the key combination";
}

std::string scroll_x11_native(const ScrollSpec& s) {
#if defined(VC_HAVE_X11) && defined(VC_HAVE_XTEST)
    Display* dpy = open_x_display();
    if (!dpy) return "Error: cannot open the X display";
    unsigned int button = s.direction == "up" ? 4 : s.direction == "down" ? 5 : s.direction == "left" ? 6 : 7;
    for (int i = 0; i < s.amount; ++i) {
        XTestFakeButtonEvent(dpy, button, True, 0);
        XTestFakeButtonEvent(dpy, button, False, 0);
        XFlush(dpy);
        usleep(8000);
    }
    XCloseDisplay(dpy);
    return "";
#else
    (void)s;
    return "unavailable";
#endif
}

std::string scroll_x11_xdotool(const ScrollSpec& s) {
    if (!command_on_path("xdotool")) return "Error: install xdotool to scroll on X11";
    std::string button = s.direction == "up" ? "4" : s.direction == "down" ? "5" : s.direction == "left" ? "6" : "7";
    auto r = run({"xdotool", "click", "--repeat", std::to_string(s.amount), "--delay", "15", button}, {}, 5000);
    return r.ok() ? "" : "Error: xdotool could not scroll";
}

std::string scroll_wayland(const ScrollSpec& s) {
    if ((s.direction == "up" || s.direction == "down") && command_on_path("ydotool")) {
        std::string dy = (s.direction == "up" ? "" : "-") + std::to_string(s.amount);
        auto r = run({"ydotool", "mousemove", "--wheel", "--", "0", dy}, {}, 5000);
        if (r.ok()) return "";
        return "Error: ydotool could not scroll (is ydotoold running?)";
    }
    if (have_x11_display() && command_on_path("xdotool")) return scroll_x11_xdotool(s);
    return "Error: scrolling on Wayland requires ydotool (or xdotool under XWayland)";
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// Tool registration
// ---------------------------------------------------------------------------------------------------------------

namespace uniximpl {
void register_unix_app_tools(Registry& r) {
    r.add({"open_app", "Launch an application by name (e.g. firefox, calculator, spotify, discord, steam).",
           schema_object({{"name", prop_string("Application name")}}, {"name"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::string name = trim(a.value("name", ""));
               if (name.empty()) return "Error: no app name given";
               if (!valid_app_name(name)) return "Error: invalid app name";
               std::string lower = to_lower(name);
               std::string slug = slugify(name);
               auto files = collect_desktop_files();
               std::string match = desktop_file_for(name, files);
               if (!match.empty()) {
                   std::string id = fs::path(match).filename().string();
                   if (command_on_path("gtk-launch") && run({"gtk-launch", id}, {}, 8000).ok()) return "Opened " + name;
                   auto tokens = desktop_exec_from_file(match);
                   if (!tokens.empty()) {
                       std::vector<std::string> rest(tokens.begin() + 1, tokens.end());
                       if (run(build_detached(tokens[0], rest)).ok()) return "Opened " + name;
                   }
               }
               for (auto& cand : {lower, slug, name}) {
                   if (!valid_app_name(cand) || cand.find('/') != std::string::npos) continue;
                   if (!find_in_path(cand, path_env()).empty() && run(build_detached(cand)).ok()) return "Opened " + name;
               }
               return "Could not find an app named '" + name + "'";
           },
           nullptr});

    r.add({"list_windows", "List the open application windows (title and program).", schema_object(json::object()),
           Tier::Safe,
           [](const json&) -> std::string {
               std::string err;
               auto ws = list_windows_linux(&err);
               if (!err.empty()) return err;
               return format_window_list(ws);
           },
           nullptr});

    r.add({"focus_window", "Bring a window to the foreground by (part of) its title or program name.",
           schema_object({{"title", prop_string("Part of the window title or the program name, e.g. 'chrome'")}}, {"title"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string query = a.value("title", "");
               if (current_session() == Session::WaylandDesktop && command_on_path("kdotool")) {
                   std::string id = kdotool_search(query);
                   if (id.empty()) return "No window matching '" + query + "'";
                   auto r = run({"kdotool", "windowactivate", id}, {}, 5000);
                   if (!r.ok()) return "Error: kdotool could not focus the window";
                   return "Focused: " + clip_str(query, 60);
               }
               std::string err;
               auto ws = list_windows_linux(&err);
               if (!err.empty()) return err;
               int idx = find_window_index(ws, query);
               if (idx < 0) return "No window matching '" + query + "'";
               auto r = run({"wmctrl", "-i", "-a", ws[idx].id}, {}, 5000);
               if (!r.ok()) return "Error: wmctrl could not focus the window";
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
               if (current_session() == Session::WaylandDesktop && !have_x11_display()) {
                   if (!command_on_path("kdotool")) return "Error: window actions on Wayland require KDE kdotool (or an X11 session)";
                   std::string id = title.empty() ? std::string() : kdotool_search(title);
                   if (id.empty() && title.empty()) kdotool_active_id(&id);
                   if (id.empty()) return "No window found";
                   if (act == "minimize") {
                       auto r = run({"kdotool", "windowminimize", id}, {}, 5000);
                       return r.ok() ? "Done: minimize " + clip_str(title.empty() ? id : title, 50) : "Error: kdotool could not minimize the window";
                   }
                   if (act == "restore" || act == "maximize") {
                       auto r = run({"kdotool", "windowactivate", id}, {}, 5000);
                       if (act == "maximize") return "Error: maximizing is not supported on Wayland by this tool";
                       return r.ok() ? "Done: restore " + clip_str(title.empty() ? id : title, 50) : "Error: kdotool could not restore the window";
                   }
                   return "Error: snapping is not supported on Wayland (needs X11 wmctrl)";
               }
               if (!have_x11_display()) return "Error: window actions need an X11 session (DISPLAY is not set)";
               std::string id;
               std::string label = title;
               if (!title.empty()) {
                   std::string err;
                   auto ws = list_windows_linux(&err);
                   if (!err.empty()) return err;
                   int idx = find_window_index(ws, title);
                   if (idx < 0) return "No window found";
                   id = ws[idx].id;
                   label = ws[idx].title;
               } else {
                   id = active_window_id();
                   if (id.empty()) return "No window found";
                   label = id;
               }
               if (act == "minimize") {
                   if (!command_on_path("xdotool")) return "Error: install xdotool to minimize windows on X11";
                   auto r = run({"xdotool", "windowminimize", id}, {}, 5000);
                   if (!r.ok()) return "Error: xdotool could not minimize the window";
               } else if (act == "maximize") {
                   auto r = run({"wmctrl", "-i", "-r", id, "-b", "add,maximized_vert,maximized_horz"}, {}, 5000);
                   if (!r.ok()) return "Error: wmctrl could not maximize the window";
               } else if (act == "restore") {
                   run({"wmctrl", "-i", "-r", id, "-b", "remove,maximized_vert,maximized_horz"}, {}, 5000);
                   auto r = run({"wmctrl", "-i", "-a", id}, {}, 5000);
                   if (!r.ok()) return "Error: wmctrl could not restore the window";
               } else {
                   int wx = 0, wy = 0, ww = 0, wh = 0;
                   bool have_area = false;
                   auto wa = run({"xprop", "-root", "_NET_WORKAREA"}, {}, 4000);
                   if (wa.ok()) have_area = parse_net_workarea(wa.output, &wx, &wy, &ww, &wh);
                   if (!have_area && command_on_path("xdotool")) {
                       auto g = run({"xdotool", "getdisplaygeometry"}, {}, 4000);
                       if (g.ok() && parse_display_geometry(g.output, &ww, &wh)) { wx = 0; wy = 0; have_area = true; }
                   }
                   if (!have_area) return "Error: could not determine the screen work area (install xprop or xdotool)";
                   int half = ww / 2;
                   int x = act == "snap_left" ? wx : wx + half;
                   run({"wmctrl", "-i", "-r", id, "-b", "remove,maximized_vert,maximized_horz"}, {}, 5000);
                   std::string geom = "0," + std::to_string(x) + "," + std::to_string(wy) + "," + std::to_string(half) + "," + std::to_string(wh);
                   auto r = run({"wmctrl", "-i", "-r", id, "-e", geom}, {}, 5000);
                   if (!r.ok()) return "Error: wmctrl could not move the window";
               }
               return "Done: " + act + " " + clip_str(label, 50);
           },
           nullptr});

    r.add({"close_app", "Close an application's windows by title or program name (asks the app to close normally).",
           schema_object({{"name", prop_string("Window title fragment or program name, e.g. 'firefox'")}}, {"name"}),
           Tier::Moderate,
           [](const json& a) -> std::string {
               std::string name = trim(a.value("name", ""));
               if (name.empty()) {
                   if (current_session() == Session::WaylandDesktop && !have_x11_display() && command_on_path("kdotool")) {
                       std::string id;
                       if (!kdotool_active_id(&id)) return "No active window";
                       auto r = run({"kdotool", "windowclose", id}, {}, 5000);
                       return r.ok() ? "Closed the active window" : "Error: kdotool could not close the active window";
                   }
                   std::string id = active_window_id();
                   if (id.empty()) return "No active window";
                   auto r = run({"wmctrl", "-i", "-c", id}, {}, 5000);
                   return r.ok() ? "Closed the active window" : "Error: wmctrl could not close the active window";
               }
               if (!valid_app_name(name)) return "Error: invalid app name";
               if (have_x11_display() && command_on_path("wmctrl")) {
                   std::string list_err;
                   auto ws = matching_windows(list_windows_linux(&list_err), name);
                   if (!ws.empty()) {
                       int ok_count = 0;
                       for (auto& w : ws)
                           if (run({"wmctrl", "-i", "-c", w.id}, {}, 5000).ok()) ++ok_count;
                       if (ok_count > 0) return "Asked " + std::to_string(ok_count) + " window(s) of '" + name + "' to close";
                   }
               }
               // Fallback: ask the process to terminate (SIGTERM). Exact process-name match; name is not an option.
               for (auto& cand : {name, to_lower(name), slugify(name)}) {
                   if (cand.empty() || cand[0] == '-') continue;
                   if (run({"pgrep", "-x", cand}, {}, 3000).ok()) {
                       auto r = run({"pkill", "-TERM", "-x", cand}, {}, 3000);
                       if (r.ok()) return "Asked '" + name + "' to close (sent SIGTERM)";
                   }
               }
               std::string err;
               auto ws = list_windows_linux(&err);
               if (!err.empty())
                   return "No open window matches '" + name + "' (" + err.substr(7) + ")";
               return "No open window matches '" + name + "'";
           },
           nullptr});
}

void register_unix_system_tools(Registry& r) {
    r.add({"get_volume", "Get the current system volume and mute state.", schema_object(json::object()), Tier::Safe,
           [](const json&) -> std::string {
               VolumeBackend b = linux_volume_backend();
               if (b == VolumeBackend::Unknown) return kNoVolumeTool;
               auto st = linux_read_volume(b);
               return st.ok ? volume_status_text(st) : "Error: no audio output device";
           },
           nullptr});

    r.add({"set_volume",
           "Set the system volume to an absolute level (0-100) or change it relatively. Use `delta` for 'a bit louder/quieter' (e.g. +10 / -10).",
           schema_object({{"level", prop_int("Absolute volume 0-100")}, {"delta", prop_int("Relative change, -100 to 100")}}),
           Tier::Safe,
           [](const json& a) -> std::string {
               VolumeBackend b = linux_volume_backend();
               if (b == VolumeBackend::Unknown) return kNoVolumeTool;
               auto cur = linux_read_volume(b);
               if (!cur.ok) return "Error: no audio output device";
               double target = cur.percent;
               if (a.contains("level") && a["level"].is_number()) target = a["level"].get<double>();
               else if (a.contains("delta") && a["delta"].is_number()) target += a["delta"].get<double>();
               else return "Error: give either level or delta";
               int t = (int)std::lround(std::clamp(target, 0.0, 100.0));
               if (!run(build_volume_set(b, t), {}, 5000).ok()) return "Error: could not set the system volume";
               if (t > 0) run(build_volume_mute(b, false), {}, 5000);
               auto st = linux_read_volume(b);
               if (!st.ok) {
                   VolumeState fallback = cur;
                   fallback.percent = t;
                   if (t > 0) fallback.muted = false;
                   return volume_status_text(fallback);
               }
               if (t > 0) st.muted = false;
               return volume_status_text(st);
           },
           nullptr});

    r.add({"toggle_mute", "Mute, unmute or toggle mute of the system audio.",
           schema_object({{"action", prop_enum("mute, unmute or toggle (default toggle)", {"mute", "unmute", "toggle"})}}),
           Tier::Safe,
           [](const json& a) -> std::string {
               VolumeBackend b = linux_volume_backend();
               if (b == VolumeBackend::Unknown) return kNoVolumeTool;
               auto cur = linux_read_volume(b);
               if (!cur.ok) return "Error: no audio output device";
               std::string act = a.value("action", "toggle");
               bool want = act == "mute" ? true : act == "unmute" ? false : !cur.muted;
               if (!run(build_volume_mute(b, want), {}, 5000).ok()) return "Error: could not change mute";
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
               bool tried = false;
               if (command_on_path("playerctl")) {
                   tried = true;
                   std::string verb = playerctl_verb(act);
                   if (run({"playerctl", verb}, {}, 5000).ok()) return "Sent " + act;
               }
               if (have_x11_display() && command_on_path("xdotool")) {
                   tried = true;
                   std::string keysym = x11_media_keysym(act);
                   if (run({"xdotool", "key", keysym}, {}, 5000).ok()) return "Sent " + act;
               }
               if (!tried) return "Error: install playerctl (or xdotool on X11) to control media playback";
               return "Error: could not control media playback";
           },
           nullptr});

    r.add({"lock_screen", "Lock the Linux session (requires the user's confirmation).", schema_object(json::object()),
           Tier::Confirm,
           [](const json&) -> std::string {
               Argv argv = build_linux_lock_argv(command_on_path("loginctl"), command_on_path("xdg-screensaver"));
               if (argv.empty()) return "Error: install systemd (loginctl) or xdg-screensaver to lock the screen";
               return run(argv, {}, 8000).ok() ? "Locked" : "Error: could not lock the screen";
           },
           [](const json&) { return std::string("Lock this session"); }});
}

// What is in front, for the input guard. Only the window and its program are known here: the focused control is not,
// so Enter and Delete ask first. (Plain Wayland other than KDE reports nothing at all.)
namespace {

app::InputContext look_at_front() {
    app::InputContext c;
    std::string id = active_window_id();
    if (id.empty()) return c;
    c.window = std::strtoull(id.c_str(), nullptr, 0);
    auto p = run({"xprop", "-id", id, "_NET_WM_PID"}, {}, 4000);
    size_t eq = p.output.find('=');
    if (p.ok() && eq != std::string::npos) {
        long pid = std::strtol(p.output.c_str() + eq + 1, nullptr, 10);
        std::ifstream comm("/proc/" + std::to_string(pid) + "/comm");
        if (pid > 0) std::getline(comm, c.process);
    }
    return c;
}

void restore_front(const app::InputContext& c) {
    if (!c.window || !command_on_path("xdotool")) return;
    run({"xdotool", "windowactivate", "--sync", std::to_string(c.window)}, {}, 4000);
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
               std::string err;
               if (current_session() == Session::WaylandDesktop) {
                   if (command_on_path("wtype") || command_on_path("ydotool")) {
                       err = type_text_wayland(text);
                   } else if (have_x11_display() && command_on_path("xdotool")) {
                       err = type_text_x11_xdotool(text);  // XWayland windows
                   } else {
                       err = type_text_wayland(text);  // explains what to install
                   }
                   if (!err.empty()) return err;
                   return "Typed " + std::to_string(w.size()) + " characters";
               }
               if (!have_x11_display()) return "Error: no display found (set DISPLAY or run in a Wayland session)";
               std::vector<uint32_t> cps;
               cps.reserve(w.size());
               for (wchar_t c : w) cps.push_back((uint32_t)c);
               err = type_text_x11_native(cps);
               if (err.empty()) return "Typed " + std::to_string(w.size()) + " characters";
               if (err != "unavailable") return err;
               err = type_text_x11_xdotool(text);
               if (!err.empty()) return err;
               return "Typed " + std::to_string(w.size()) + " characters";
           },
           nullptr}, "text", true, probe));

    r.add(guard_input({"press_hotkey", "Press a keyboard shortcut or key, e.g. 'ctrl+s', 'alt+tab', 'win+d', 'ctrl+shift+t', 'enter', 'f5'.",
           schema_object({{"keys", prop_string("Keys joined with '+', e.g. ctrl+c")}}, {"keys"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::string spec = to_lower(a.value("keys", ""));
               Hotkey h = parse_hotkey(spec);
               if (!h.error.empty()) return h.error;
               std::string err;
               if (current_session() == Session::WaylandDesktop) {
                   if (command_on_path("wtype")) {
                       err = send_hotkey_wayland(h);
                   } else if (have_x11_display() && command_on_path("xdotool")) {
                       std::vector<std::string> parts;
                       for (auto& m : h.mods) parts.push_back(x11_modifier_keysym(m));
                       if (!h.key.empty()) parts.push_back(x11_keysym_for_key(h.key));
                       std::string combo;
                       for (auto& p : parts) {
                           if (p.empty()) return "Error: unknown key '" + h.key + "'";
                           if (!combo.empty()) combo += "+";
                           combo += p;
                       }
                       auto r = run({"xdotool", "key", "--", combo}, {}, 5000);
                       err = r.ok() ? "" : "Error: xdotool could not send the key combination";
                   } else {
                       err = send_hotkey_wayland(h);
                   }
                   if (!err.empty()) return err;
                   return "Pressed " + spec;
               }
               if (!have_x11_display()) return "Error: no display found (set DISPLAY or run in a Wayland session)";
               err = send_hotkey_x11_native(h);
               if (err.empty()) return "Pressed " + spec;
               if (err != "unavailable") return err;
               if (!command_on_path("xdotool")) return "Error: install xdotool to press hotkeys on X11";
               std::vector<std::string> parts;
               for (auto& m : h.mods) parts.push_back(x11_modifier_keysym(m));
               if (!h.key.empty()) parts.push_back(x11_keysym_for_key(h.key));
               std::string combo;
               for (auto& p : parts) {
                   if (p.empty()) return "Error: unknown key '" + h.key + "'";
                   if (!combo.empty()) combo += "+";
                   combo += p;
               }
               auto r = run({"xdotool", "key", "--", combo}, {}, 5000);
               if (!r.ok()) return "Error: xdotool could not send the key combination";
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
               std::string err;
               if (current_session() == Session::WaylandDesktop) {
                   if (command_on_path("ydotool") || (have_x11_display() && command_on_path("xdotool"))) {
                       err = scroll_wayland(s);
                       if (!err.empty()) return err;
                       return "Scrolled " + s.direction + " " + std::to_string(s.amount);
                   }
                   return scroll_wayland(s);
               }
               if (!have_x11_display()) return "Error: no display found (set DISPLAY or run in a Wayland session)";
               err = scroll_x11_native(s);
               if (err.empty()) return "Scrolled " + s.direction + " " + std::to_string(s.amount);
               if (err != "unavailable") return err;
               err = scroll_x11_xdotool(s);
               if (!err.empty()) return err;
               return "Scrolled " + s.direction + " " + std::to_string(s.amount);
           },
           nullptr});
}
}  // namespace uniximpl

}  // namespace vc::tools
