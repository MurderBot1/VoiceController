// Shared, mostly portable pieces of the macOS/Linux built-in tools (A11 tools-unix).
// Pure logic lives in functions at the top; tool registrations are at the bottom. Every shell-out goes through
// platform::run_process with separate argv elements, so user text is never interpreted as shell syntax.
#include "posix/tools_unix_common.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <regex>
#include <sstream>

#include "platform/process.h"
#include "platform/sysinfo.h"
#include "tools/builtin.h"
#include "util.h"

#ifdef __APPLE__
#include <sys/sysctl.h>
#include <sys/time.h>
#endif

namespace vc::tools::uniximpl {
namespace fs = std::filesystem;

// ---------------------------------------------------------------------------------------------------------------
// Process runner helpers
// ---------------------------------------------------------------------------------------------------------------

RunOut run(const Argv& argv, const std::string& in, int timeout_ms, size_t max_output) {
    platform::ProcessOptions o;
    o.timeout_ms = timeout_ms;
    o.max_output = max_output;
    o.stdin_data = in;
    auto r = platform::run_process(argv, o);
    return {r.started, r.timed_out, r.exit_code, r.output};
}

std::string find_in_path(const std::string& name, const std::string& path_env) {
    if (name.empty() || name.find('/') != std::string::npos) return "";
    std::stringstream ss(path_env);
    std::string dir;
    while (std::getline(ss, dir, ':')) {
        if (dir.empty()) dir = ".";
        std::string cand = dir + "/" + name;
        struct stat st{};
        if (stat(cand.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(cand.c_str(), X_OK) == 0) return cand;
    }
    return "";
}

bool command_on_path(const std::string& name) {
    const char* p = std::getenv("PATH");
    return !find_in_path(name, p ? p : "").empty();
}

std::string clip_str(const std::string& s, size_t n) { return s.size() <= n ? s : s.substr(0, n) + "..."; }

std::string trim_nl(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

Argv build_detached(const std::string& program, const std::vector<std::string>& args) {
    // $0 is the program, "$@" the remaining args: sh resolves both through PATH and never parses them as code.
    Argv a = {"sh", "-c", "nohup \"$0\" \"$@\" >/dev/null 2>&1 &", program};
    a.insert(a.end(), args.begin(), args.end());
    return a;
}

// ---------------------------------------------------------------------------------------------------------------
// Session detection
// ---------------------------------------------------------------------------------------------------------------

Session detect_session(const std::string& wayland_display, const std::string& session_type, const std::string& display) {
    if (!wayland_display.empty()) return Session::WaylandDesktop;
    std::string st = to_lower(trim(session_type));
    if (st == "wayland") return Session::WaylandDesktop;
    if (!display.empty() || st == "x11") return Session::X11Desktop;
    return Session::NoSession;
}

Session current_session() {
    auto env = [](const char* k) { const char* v = std::getenv(k); return v ? std::string(v) : std::string(); };
    return detect_session(env("WAYLAND_DISPLAY"), env("XDG_SESSION_TYPE"), env("DISPLAY"));
}

// ---------------------------------------------------------------------------------------------------------------
// Window matching
// ---------------------------------------------------------------------------------------------------------------

int window_match_score(const std::string& query, const std::string& title, const std::string& process) {
    std::string q = to_lower(query);
    std::string t = to_lower(title), p = to_lower(process);
    std::string pbase = p.size() > 4 && p.substr(p.size() - 4) == ".exe" ? p.substr(0, p.size() - 4) : p;
    if (pbase == q || p == q) return 3;
    if (t == q) return 3;
    if (t.find(q) != std::string::npos) return 2;
    if (pbase.find(q) != std::string::npos || q.find(pbase) != std::string::npos) return 1;
    return 0;
}

int find_window_index(const std::vector<WindowEntry>& windows, const std::string& query) {
    int best = -1, best_score = 0;
    for (size_t i = 0; i < windows.size(); ++i) {
        int score = window_match_score(query, windows[i].title, windows[i].process);
        if (score > best_score) {
            best_score = score;
            best = (int)i;
        }
    }
    return best;
}

std::vector<WindowEntry> matching_windows(const std::vector<WindowEntry>& windows, const std::string& query) {
    std::string q = to_lower(query);
    std::vector<WindowEntry> out;
    for (auto& w : windows) {
        std::string p = to_lower(w.process);
        std::string base = p.size() > 4 && p.substr(p.size() - 4) == ".exe" ? p.substr(0, p.size() - 4) : p;
        if (to_lower(w.title).find(q) != std::string::npos || base == q) out.push_back(w);
    }
    return out;
}

std::string format_window_list(const std::vector<WindowEntry>& windows, size_t limit) {
    std::string out;
    size_t n = 0;
    for (auto& w : windows) {
        out += "- " + clip_str(w.title, 70) + " [" + w.process + "]\n";
        if (++n >= limit) break;
    }
    return out.empty() ? "No windows found" : out;
}

// ---------------------------------------------------------------------------------------------------------------
// Hotkey / scroll argument parsing
// ---------------------------------------------------------------------------------------------------------------

Hotkey parse_hotkey(const std::string& spec_in) {
    Hotkey h;
    static const std::map<std::string, std::string> mod_aliases = {
        {"ctrl", "ctrl"},      {"control", "ctrl"}, {"shift", "shift"}, {"alt", "alt"},
        {"option", "alt"},     {"win", "meta"},     {"windows", "meta"}, {"super", "meta"},
        {"cmd", "meta"},       {"command", "meta"}, {"meta", "meta"},
    };
    static const std::map<std::string, std::string> key_aliases = {
        {"enter", "enter"},   {"return", "enter"},       {"tab", "tab"},           {"esc", "escape"},
        {"escape", "escape"}, {"space", "space"},        {"backspace", "backspace"}, {"delete", "delete"},
        {"del", "delete"},    {"insert", "insert"},      {"home", "home"},         {"end", "end"},
        {"pageup", "pageup"}, {"pgup", "pageup"},        {"pagedown", "pagedown"}, {"pgdn", "pagedown"},
        {"up", "up"},         {"down", "down"},          {"left", "left"},         {"right", "right"},
        {"printscreen", "printscreen"}, {"prtsc", "printscreen"}, {"plus", "plus"}, {"minus", "minus"},
    };
    std::string spec = to_lower(spec_in);
    std::stringstream ss(spec);
    std::string tok;
    while (std::getline(ss, tok, '+')) {
        tok = trim(tok);
        if (tok.empty()) continue;
        auto mi = mod_aliases.find(tok);
        if (mi != mod_aliases.end()) {
            h.mods.push_back(mi->second);
            continue;
        }
        auto ki = key_aliases.find(tok);
        if (ki != key_aliases.end()) {
            h.key = ki->second;
            continue;
        }
        if (tok.size() >= 2 && tok[0] == 'f' && std::isdigit((unsigned char)tok[1])) {
            bool digits = true;
            for (size_t i = 1; i < tok.size(); ++i) digits = digits && std::isdigit((unsigned char)tok[i]);
            int n = digits ? std::atoi(tok.c_str() + 1) : 0;
            if (digits && n >= 1 && n <= 24) {
                h.key = "f" + std::to_string(n);
                continue;
            }
        }
        if (tok.size() == 1 && std::isprint((unsigned char)tok[0])) {
            h.key = tok;
            continue;
        }
        h.error = "Error: unknown key '" + tok + "'";
        h.mods.clear();
        h.key.clear();
        return h;
    }
    if (h.key.empty() && h.mods.empty()) h.error = "Error: no keys given";
    return h;
}

ScrollSpec parse_scroll(const json& args) {
    ScrollSpec s;
    std::string d = args.value("direction", "down");
    if (d == "up" || d == "down" || d == "left" || d == "right") s.direction = d;
    int amount = 3;
    if (args.contains("amount") && args["amount"].is_number()) amount = args["amount"].get<int>();
    s.amount = std::clamp(amount, 1, 50);
    return s;
}

// ---------------------------------------------------------------------------------------------------------------
// Volume
// ---------------------------------------------------------------------------------------------------------------

VolumeBackend choose_volume_backend(bool wpctl, bool pactl, bool amixer) {
    if (wpctl) return VolumeBackend::Wpctl;
    if (pactl) return VolumeBackend::Pactl;
    if (amixer) return VolumeBackend::Amixer;
    return VolumeBackend::Unknown;
}

VolumeState parse_wpctl_volume(const std::string& out) {
    VolumeState st;
    auto pos = out.find("Volume:");
    if (pos == std::string::npos) return st;
    double v = std::atof(out.c_str() + pos + 7);
    st.percent = (int)std::lround(v * 100.0);
    st.muted = out.find("[MUTED]") != std::string::npos;
    st.ok = true;
    return st;
}

VolumeState parse_pactl_volume(const std::string& volume_out, const std::string& mute_out) {
    VolumeState st;
    auto pos = volume_out.find("Volume:");
    if (pos == std::string::npos) return st;
    auto pct = volume_out.find('%', pos);
    if (pct == std::string::npos) return st;
    size_t s = pct;
    while (s > pos && std::isdigit((unsigned char)volume_out[s - 1])) --s;
    if (s == pct) return st;
    st.percent = std::atoi(volume_out.substr(s, pct - s).c_str());
    st.muted = to_lower(mute_out).find("mute: yes") != std::string::npos;
    st.ok = true;
    return st;
}

VolumeState parse_amixer_volume(const std::string& out) {
    VolumeState st;
    auto pct = out.find('%');
    if (pct == std::string::npos) return st;
    size_t s = pct;
    while (s > 0 && std::isdigit((unsigned char)out[s - 1])) --s;
    if (s == pct) return st;
    st.percent = std::atoi(out.substr(s, pct - s).c_str());
    st.muted = out.find("[off]") != std::string::npos;
    st.ok = true;
    return st;
}

VolumeState parse_mac_volume(const std::string& volume_out, const std::string& mute_out) {
    VolumeState st;
    std::string v = trim(volume_out);
    if (v.empty()) return st;
    char* end = nullptr;
    long n = std::strtol(v.c_str(), &end, 10);
    if (end == v.c_str()) return st;
    st.percent = (int)std::clamp<long>(n, 0, 100);
    st.muted = to_lower(trim(mute_out)) == "true";
    st.ok = true;
    return st;
}

Argv build_volume_get(VolumeBackend b) {
    switch (b) {
        case VolumeBackend::Wpctl: return {"wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@"};
        case VolumeBackend::Pactl: return {"pactl", "get-sink-volume", "@DEFAULT_SINK@"};
        case VolumeBackend::Amixer: return {"amixer", "get", "Master"};
        default: return {};
    }
}

Argv build_volume_get_mute(VolumeBackend b) {
    if (b == VolumeBackend::Pactl) return {"pactl", "get-sink-mute", "@DEFAULT_SINK@"};
    return {};
}

Argv build_volume_set(VolumeBackend b, int percent) {
    std::string p = std::to_string(std::clamp(percent, 0, 100)) + "%";
    switch (b) {
        case VolumeBackend::Wpctl: return {"wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", p};
        case VolumeBackend::Pactl: return {"pactl", "set-sink-volume", "@DEFAULT_SINK@", p};
        case VolumeBackend::Amixer: return {"amixer", "-q", "set", "Master", p};
        default: return {};
    }
}

Argv build_volume_mute(VolumeBackend b, bool mute) {
    switch (b) {
        case VolumeBackend::Wpctl: return {"wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", mute ? "1" : "0"};
        case VolumeBackend::Pactl: return {"pactl", "set-sink-mute", "@DEFAULT_SINK@", mute ? "1" : "0"};
        case VolumeBackend::Amixer: return {"amixer", "-q", "set", "Master", mute ? "mute" : "unmute"};
        default: return {};
    }
}

std::string volume_status_text(const VolumeState& st) {
    return "Volume is " + std::to_string(st.percent) + "%" + (st.muted ? " (muted)" : "");
}

// ---------------------------------------------------------------------------------------------------------------
// Media keys
// ---------------------------------------------------------------------------------------------------------------

std::string playerctl_verb(const std::string& action) {
    if (action == "play_pause") return "play-pause";
    if (action == "next") return "next";
    if (action == "previous") return "previous";
    if (action == "stop") return "stop";
    return "";
}

std::string x11_media_keysym(const std::string& action) {
    if (action == "play_pause") return "XF86AudioPlay";
    if (action == "next") return "XF86AudioNext";
    if (action == "previous") return "XF86AudioPrev";
    if (action == "stop") return "XF86AudioStop";
    return "";
}

// ---------------------------------------------------------------------------------------------------------------
// Clipboard
// ---------------------------------------------------------------------------------------------------------------

ClipboardBackend choose_clipboard_backend(bool wayland, bool wl, bool xclip, bool xsel) {
    if (wayland && wl) return ClipboardBackend::Wl;
    if (xclip) return ClipboardBackend::Xclip;
    if (xsel) return ClipboardBackend::Xsel;
    if (wl) return ClipboardBackend::Wl;
    return ClipboardBackend::Unknown;
}

Argv build_clipboard_get(ClipboardBackend b) {
    switch (b) {
        case ClipboardBackend::Wl: return {"wl-paste", "--no-newline"};
        case ClipboardBackend::Xclip: return {"xclip", "-selection", "clipboard", "-o"};
        case ClipboardBackend::Xsel: return {"xsel", "--clipboard", "--output"};
        default: return {};
    }
}

Argv build_clipboard_set(ClipboardBackend b) {
    // These helpers fork into the background to serve the selection; redirect their streams (constant script, no
    // user data) so run_process does not wait on the inherited pipe. Text arrives on stdin.
    switch (b) {
        case ClipboardBackend::Wl: return {"sh", "-c", "exec wl-copy >/dev/null 2>&1"};
        case ClipboardBackend::Xclip: return {"sh", "-c", "exec xclip -selection clipboard >/dev/null 2>&1"};
        case ClipboardBackend::Xsel: return {"sh", "-c", "exec xsel --clipboard --input >/dev/null 2>&1"};
        default: return {};
    }
}

// ---------------------------------------------------------------------------------------------------------------
// X11 key names
// ---------------------------------------------------------------------------------------------------------------

std::string x11_keysym_for_key(const std::string& key) {
    static const std::map<std::string, std::string> named = {
        {"enter", "Return"},      {"tab", "Tab"},           {"escape", "Escape"},   {"space", "space"},
        {"backspace", "BackSpace"}, {"delete", "Delete"},   {"insert", "Insert"},   {"home", "Home"},
        {"end", "End"},           {"pageup", "Prior"},      {"pagedown", "Next"},   {"up", "Up"},
        {"down", "Down"},         {"left", "Left"},         {"right", "Right"},     {"printscreen", "Print"},
        {"plus", "plus"},         {"minus", "minus"},
    };
    auto it = named.find(key);
    if (it != named.end()) return it->second;
    if (key.size() >= 2 && key[0] == 'f' && std::isdigit((unsigned char)key[1])) return "F" + key.substr(1);
    if (key.size() == 1) {
        char c = key[0];
        if (std::isalnum((unsigned char)c)) return key;
        switch (c) {
            case '=': return "equal";
            case ',': return "comma";
            case '.': return "period";
            case '/': return "slash";
            case ';': return "semicolon";
            case '\'': return "apostrophe";
            case '\\': return "backslash";
            case '`': return "grave";
            case '[': return "bracketleft";
            case ']': return "bracketright";
            default: return "";
        }
    }
    return "";
}

std::string x11_modifier_keysym(const std::string& mod) {
    if (mod == "ctrl") return "Control_L";
    if (mod == "shift") return "Shift_L";
    if (mod == "alt") return "Alt_L";
    if (mod == "meta") return "Super_L";
    return "";
}

// ---------------------------------------------------------------------------------------------------------------
// Linux window-manager / desktop text parsing
// ---------------------------------------------------------------------------------------------------------------

std::vector<WindowEntry> parse_wmctrl_lp(const std::string& out) {
    std::vector<WindowEntry> res;
    std::istringstream ss(out);
    std::string line;
    while (std::getline(ss, line)) {
        std::istringstream ls(line);
        std::string id;
        std::string desk, pid_s, host;
        if (!(ls >> id >> desk >> pid_s)) continue;
        if (id.rfind("0x", 0) != 0 && id.rfind("0X", 0) != 0) continue;
        char* end = nullptr;
        long pid = std::strtol(pid_s.c_str(), &end, 10);
        if (end == pid_s.c_str()) continue;
        ls >> host;  // wmctrl -lp: id desktop pid hostname title...
        std::string title;
        std::getline(ls, title);
        size_t start = title.find_first_not_of(' ');
        if (start == std::string::npos) continue;
        title = title.substr(start);
        if (!title.empty() && title.back() == '\r') title.pop_back();
        if (title.empty()) continue;
        WindowEntry w;
        w.id = to_lower(id);
        w.pid = (int)pid;
        w.title = title;
        res.push_back(w);
    }
    return res;
}

std::map<int, std::string> parse_ps_comm(const std::string& out) {
    std::map<int, std::string> res;
    std::istringstream ss(out);
    std::string line;
    while (std::getline(ss, line)) {
        std::istringstream ls(line);
        int pid = 0;
        if (!(ls >> pid)) continue;
        std::string comm;
        std::getline(ls, comm);
        comm = trim(comm);
        if (!comm.empty()) res[pid] = comm;
    }
    return res;
}

Argv build_ps_comm(const std::vector<int>& pids) {
    if (pids.empty()) return {};
    std::string list;
    for (int p : pids) {
        if (!list.empty()) list += ",";
        list += std::to_string(p);
    }
    return {"ps", "-o", "pid=,comm=", "-p", list};
}

std::string parse_xprop_active_window(const std::string& out) {
    auto pos = out.find("window id #");
    if (pos == std::string::npos) return "";
    std::istringstream ss(out.substr(pos + 11));
    std::string id;
    if (!(ss >> id)) return "";
    if (id.rfind("0x", 0) != 0 && id.rfind("0X", 0) != 0) return "";
    id = to_lower(id);
    if (id == "0x0") return "";
    return id;
}

bool parse_net_workarea(const std::string& out, int* x, int* y, int* w, int* h) {
    auto eq = out.find('=');
    if (eq == std::string::npos) return false;
    int v[4] = {0, 0, 0, 0};
    const char* p = out.c_str() + eq + 1;
    for (int i = 0; i < 4; ++i) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!std::isdigit((unsigned char)*p) && *p != '-') return false;
        char* end = nullptr;
        v[i] = (int)std::strtol(p, &end, 10);
        if (end == p) return false;
        p = end;
        while (*p == ' ' || *p == '\t') ++p;
        if (i < 3) {
            if (*p != ',') return false;
            ++p;
        }
    }
    *x = v[0];
    *y = v[1];
    *w = v[2];
    *h = v[3];
    return v[2] > 0 && v[3] > 0;
}

bool parse_display_geometry(const std::string& out, int* w, int* h) {
    std::istringstream ss(out);
    int a = 0, b = 0;
    if (!(ss >> a >> b) || a <= 0 || b <= 0) return false;
    *w = a;
    *h = b;
    return true;
}

std::vector<std::string> split_desktop_exec(const std::string& exec_line) {
    std::vector<std::string> out;
    std::string cur;
    bool in_tok = false, quoted = false;
    for (size_t i = 0; i < exec_line.size(); ++i) {
        char c = exec_line[i];
        if (quoted) {
            if (c == '\\' && i + 1 < exec_line.size()) {
                cur += exec_line[++i];
            } else if (c == '"') {
                quoted = false;
            } else {
                cur += c;
            }
        } else if (c == '"') {
            quoted = true;
            in_tok = true;
        } else if (c == ' ' || c == '\t') {
            if (in_tok) {
                out.push_back(cur);
                cur.clear();
                in_tok = false;
            }
        } else {
            cur += c;
            in_tok = true;
        }
    }
    if (in_tok) out.push_back(cur);
    std::vector<std::string> res;
    for (auto& t : out) {
        if (t.size() == 2 && t[0] == '%') continue;  // field codes (%f %F %u %U ...)
        if (!t.empty()) res.push_back(t);
    }
    return res;
}

std::string desktop_file_for(const std::string& query, const std::vector<std::string>& desktop_files) {
    std::string q = to_lower(trim(query));
    if (q.empty()) return "";
    std::string slug;
    for (char c : q) slug += c == ' ' ? '-' : c;
    std::string best;
    int best_score = 0;
    for (auto& file : desktop_files) {
        std::string stem = to_lower(fs::path(file).stem().string());
        if (stem.find("uninstall") != std::string::npos) continue;
        int score = 0;
        if (stem == q || stem == slug) score = 3;
        else if (stem.find(q) != std::string::npos || stem.find(slug) != std::string::npos) score = 2;
        if (score == 0) continue;
        if (score > best_score || (score == best_score && (stem.size() < fs::path(best).stem().string().size() ||
                                                           (stem.size() == fs::path(best).stem().string().size() && file < best)))) {
            best_score = score;
            best = file;
        }
    }
    return best;
}

// ---------------------------------------------------------------------------------------------------------------
// Read-only shell allowlist
// ---------------------------------------------------------------------------------------------------------------

bool is_readonly_shell(const std::string& cmd) {
    std::string c = trim(cmd);
    if (c.empty() || c.size() > 400) return false;
    // No shell syntax, quoting, expansion, redirection or chaining.
    static const std::regex bad(R"([;&><`$(){}|\\'"\n\r*?~#])");
    if (std::regex_search(c, bad)) return false;
    std::istringstream ss(c);
    std::vector<std::string> tok;
    std::string t;
    while (ss >> t) tok.push_back(t);
    if (tok.empty()) return false;
    if (tok[0].find('/') != std::string::npos || tok[0].find('=') != std::string::npos) return false;

    static const std::vector<std::string> simple = {
        "ls", "cat", "head", "tail", "wc", "df", "du", "free", "uptime", "uname", "whoami", "id",
        "ps", "pgrep", "pwd", "stat", "file", "which", "lsblk", "lscpu", "lsusb", "findmnt",
    };
    if (std::find(simple.begin(), simple.end(), tok[0]) != simple.end()) return true;
    if (tok[0] == "date" || tok[0] == "hostname" || tok[0] == "printenv") return tok.size() == 1;
    if (tok[0] == "systemctl") {
        if (tok.size() < 2) return false;
        const std::string& sub = tok[1];
        return sub == "status" || sub == "is-active" || sub == "is-enabled" || sub == "is-failed" ||
               sub == "list-units" || sub == "list-unit-files" || sub == "show";
    }
    if (tok[0] == "git") {
        if (tok.size() < 2) return false;
        const std::string& sub = tok[1];
        return sub == "status" || sub == "log" || sub == "diff" || sub == "show" || sub == "rev-parse" ||
               sub == "describe" || (sub == "branch" && tok.size() == 2);
    }
    return false;
}

// ---------------------------------------------------------------------------------------------------------------
// Common tools (open_url, web_search, clipboard, files, system stats, run_shell)
// ---------------------------------------------------------------------------------------------------------------

namespace {

bool open_target(const std::string& target) {
#ifdef __APPLE__
    return run({"open", target}, {}, 8000).ok();
#else
    return run({"xdg-open", target}, {}, 8000).ok();
#endif
}

fs::path home_dir() {
    const char* h = std::getenv("HOME");
    return fs::path(h && *h ? h : "/");
}

fs::path known_folder(const std::string& name) {
    std::string n = to_lower(name);
    fs::path h = home_dir();
    static const char* known[] = {"documents", "downloads", "desktop", "pictures", "music", "videos"};
    for (auto k : known) {
        if (n == k) {
            std::string dir = k;
            if (n == "videos" && !fs::exists(h / "Videos")) dir = "movies";  // macOS calls it Movies
            dir[0] = (char)std::toupper((unsigned char)dir[0]);
            return h / dir;
        }
    }
    return h;
}

fs::path resolve_folder(const std::string& folder) {
    if (folder.empty()) return known_folder("");
    std::string n = to_lower(folder);
    if (n == "documents" || n == "downloads" || n == "desktop" || n == "pictures" || n == "music" || n == "videos")
        return known_folder(n);
    fs::path p = folder;
    std::error_code ec;
    return fs::is_directory(p, ec) ? p : known_folder("");
}

std::string get_clipboard_text() {
    std::string out;
#ifdef __APPLE__
    auto r = run({"pbpaste"});
    if (!r.ok()) return "Error: could not read the clipboard";
    out = r.output;
#else
    bool wayland = current_session() == Session::WaylandDesktop;
    ClipboardBackend b = choose_clipboard_backend(wayland, command_on_path("wl-paste"), command_on_path("xclip"),
                                                  command_on_path("xsel"));
    if (b == ClipboardBackend::Unknown) return "Error: no clipboard tool found (install wl-clipboard or xclip)";
    auto r = run(build_clipboard_get(b));
    if (!r.ok()) return "The clipboard has no text";
    out = r.output;
#endif
    return out.empty() ? "The clipboard has no text" : clip_str(out, 2000);
}

std::string set_clipboard_text(const std::string& text) {
#ifdef __APPLE__
    return run({"pbcopy"}, text, 8000).ok() ? "Copied to the clipboard" : "Error: could not write the clipboard";
#else
    bool wayland = current_session() == Session::WaylandDesktop;
    ClipboardBackend b = choose_clipboard_backend(wayland, command_on_path("wl-copy"), command_on_path("xclip"),
                                                  command_on_path("xsel"));
    if (b == ClipboardBackend::Unknown) return "Error: no clipboard tool found (install wl-clipboard or xclip)";
    return run(build_clipboard_set(b), text, 8000).ok() ? "Copied to the clipboard" : "Error: could not write the clipboard";
#endif
}

std::string read_proc_file(const char* path) {
    std::string s;
    read_text_file(path, s);
    return s;
}

std::string uptime_text() {
    long long up = 0;
#ifdef __APPLE__
    struct timeval bt{};
    size_t len = sizeof(bt);
    if (sysctlbyname("kern.boottime", &bt, &len, nullptr, 0) == 0)
        up = (long long)std::time(nullptr) - (long long)bt.tv_sec;
#else
    up = (long long)std::atof(read_proc_file("/proc/uptime").c_str());
#endif
    char b[64];
    snprintf(b, sizeof(b), "%lld h %lld min", up / 3600, (up / 60) % 60);
    return b;
}

#ifndef __APPLE__
bool cpu_times(unsigned long long* idle, unsigned long long* total) {
    std::istringstream ss(read_proc_file("/proc/stat"));
    std::string label;
    unsigned long long v[8] = {};
    ss >> label;
    if (label != "cpu") return false;
    for (auto& x : v) ss >> x;
    *idle = v[3] + v[4];
    *total = 0;
    for (auto x : v) *total += x;
    return true;
}
#endif

double used_memory_bytes(uint64_t total) {
#ifdef __APPLE__
    auto r = run({"vm_stat"});
    if (!r.ok()) return 0;
    double page = 4096;
    std::istringstream ss(r.output);
    std::string line;
    double avail = 0;
    while (std::getline(ss, line)) {
        auto pos = line.find("page size of ");
        if (pos != std::string::npos) page = std::atof(line.c_str() + pos + 13);
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        auto val = [&] { return std::atof(line.c_str() + colon + 1); };
        if (line.rfind("Pages free", 0) == 0 || line.rfind("Pages inactive", 0) == 0 ||
            line.rfind("Pages speculative", 0) == 0)
            avail += val() * page;
    }
    return (double)total - avail;
#else
    std::istringstream ss(read_proc_file("/proc/meminfo"));
    std::string key;
    unsigned long long kb = 0;
    std::string unit;
    double avail = -1;
    while (ss >> key >> kb) {
        std::getline(ss, unit);
        if (key == "MemAvailable:") avail = (double)kb * 1024.0;
    }
    return avail < 0 ? 0 : (double)total - avail;
#endif
}

std::string battery_text() {
#ifdef __APPLE__
    auto r = run({"pmset", "-g", "batt"});
    if (!r.ok()) return "no battery";
    const std::string& out = r.output;
    auto p = out.find('%');
    if (p == std::string::npos) return "no battery";
    size_t s = p;
    while (s > 0 && std::isdigit((unsigned char)out[s - 1])) --s;
    std::string res = out.substr(s, p - s + 1);
    if (out.find("AC Power") != std::string::npos) res += " (plugged in)";
    return res;
#else
    std::error_code ec;
    for (auto& e : fs::directory_iterator("/sys/class/power_supply", ec)) {
        std::string name = e.path().filename().string();
        if (name.rfind("BAT", 0) != 0) continue;
        std::string cap = trim(read_proc_file((e.path() / "capacity").string().c_str()));
        std::string st = trim(read_proc_file((e.path() / "status").string().c_str()));
        if (cap.empty()) continue;
        return cap + "%" + (st == "Charging" || st == "Full" ? " (charging/plugged in)" : "");
    }
    return "no battery";
#endif
}

std::string system_stats() {
    auto info = platform::system_info();
    char cpu[96];
#ifdef __APPLE__
    double la[3] = {0, 0, 0};
    getloadavg(la, 3);
    snprintf(cpu, sizeof(cpu), "CPU load average %.2f over %u cores", la[0], info.cpu_count);
#else
    unsigned long long i1 = 0, t1 = 0, i2 = 0, t2 = 0;
    bool ok = cpu_times(&i1, &t1);
    if (ok) usleep(300 * 1000);
    ok = ok && cpu_times(&i2, &t2) && t2 > t1;
    snprintf(cpu, sizeof(cpu), "CPU %.0f%%", ok ? 100.0 * (1.0 - (double)(i2 - i1) / (double)(t2 - t1)) : 0.0);
#endif
    double total_gb = (double)info.ram_bytes / 1073741824.0;
    double used_gb = used_memory_bytes(info.ram_bytes) / 1073741824.0;
    std::error_code ec;
    auto sp = fs::space("/", ec);
    char buf[512];
    snprintf(buf, sizeof(buf), "%s, memory %.1f of %.1f GB used, / drive %.0f GB free, battery %s, uptime %s", cpu,
             used_gb, total_gb, ec ? 0.0 : (double)sp.available / 1073741824.0, battery_text().c_str(),
             uptime_text().c_str());
    return buf;
}

}  // namespace

void register_unix_common_tools(Registry& r) {
    r.add({"open_url", "Open a web address (http/https) in the default browser.",
           schema_object({{"url", prop_string("The URL, e.g. https://example.com or example.com")}}, {"url"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::string url = trim(a.value("url", ""));
               if (url.empty()) return "Error: no URL";
               std::string lower = to_lower(url);
               if (lower.rfind("http://", 0) != 0 && lower.rfind("https://", 0) != 0) {
                   if (lower.find("://") != std::string::npos || lower.find(':') < lower.find('.'))
                       return "Error: only http and https links can be opened";
                   url = "https://" + url;
               }
               return open_target(url) ? "Opened " + url : "Error: could not open the link";
           },
           nullptr});

    r.add({"web_search", "Search the web in the default browser.",
           schema_object({{"query", prop_string("What to search for")},
                          {"engine", prop_enum("Search site (default google)", {"google", "bing", "duckduckgo", "youtube"})}},
                         {"query"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string q = trim(a.value("query", ""));
               if (q.empty()) return "Error: empty query";
               std::string e = a.value("engine", "google");
               std::string base = e == "bing"        ? "https://www.bing.com/search?q="
                                  : e == "duckduckgo" ? "https://duckduckgo.com/?q="
                                  : e == "youtube"    ? "https://www.youtube.com/results?search_query="
                                                      : "https://www.google.com/search?q=";
               return open_target(base + url_encode(q)) ? "Searched " + e + " for '" + q + "'"
                                                        : "Error: could not open the browser";
           },
           nullptr});

    r.add({"get_system_stats", "Report CPU load, memory use, disk space, battery and uptime.", schema_object(json::object()),
           Tier::Safe, [](const json&) -> std::string { return system_stats(); }, nullptr});

    r.add({"get_clipboard", "Read the text currently on the clipboard.", schema_object(json::object()), Tier::Safe,
           [](const json&) -> std::string { return get_clipboard_text(); }, nullptr});

    r.add({"set_clipboard", "Put text on the clipboard.", schema_object({{"text", prop_string("Text to copy")}}, {"text"}),
           Tier::Safe, [](const json& a) -> std::string { return set_clipboard_text(a.value("text", "")); }, nullptr});

    r.add({"search_files", "Find files by (part of) name. Searches Documents/Downloads/Desktop/etc. or a given folder.",
           schema_object({{"query", prop_string("Part of the file name")},
                          {"folder", prop_string("documents, downloads, desktop, pictures, music, videos, or a full folder path; default: user profile")}},
                         {"query"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string q = to_lower(trim(a.value("query", "")));
               if (q.empty()) return "Error: empty query";
               fs::path root = resolve_folder(a.value("folder", ""));
               std::vector<fs::path> hits;
               auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
               std::error_code ec;
               for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
                    it != fs::recursive_directory_iterator(); it.increment(ec)) {
                   if (ec) { ec.clear(); continue; }
                   if (std::chrono::steady_clock::now() > deadline || hits.size() >= 15) break;
                   std::string name = to_lower(it->path().filename().string());
                   if (it.depth() > 6 || name == "library" || name == ".cache" || name == "node_modules" || name == ".git") {
                       it.disable_recursion_pending();
                       continue;
                   }
                   if (name.find(q) != std::string::npos) hits.push_back(it->path());
               }
               if (hits.empty()) return "No files matching '" + q + "' under " + root.string();
               std::string out;
               for (auto& h : hits) out += h.string() + "\n";
               return out;
           },
           nullptr});

    r.add({"read_file", "Read the text of a small text file (max ~4000 characters returned).",
           schema_object({{"path", prop_string("Full path of the file")}}, {"path"}), Tier::Moderate,
           [](const json& a) -> std::string {
               fs::path p = a.value("path", "");
               std::error_code ec;
               if (!fs::is_regular_file(p, ec)) return "Error: file not found";
               if (fs::file_size(p, ec) > 2 * 1024 * 1024) return "Error: file is larger than 2 MB";
               std::string data;
               if (!read_text_file(p, data)) return "Error: cannot read the file";
               if (data.find('\0') != std::string::npos) return "Error: this looks like a binary file";
               return clip_str(data, 4000);
           },
           nullptr});

    r.add({"write_note", "Save a quick note to a text file in Documents/VoiceController Notes.",
           schema_object({{"text", prop_string("The note text")}, {"title", prop_string("Optional short title / file name")}},
                         {"text"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string text = a.value("text", "");
               if (text.empty()) return "Error: empty note";
               fs::path dir = known_folder("documents") / "VoiceController Notes";
               if (const char* o = std::getenv("VC_NOTES_DIR"); o && *o) dir = o;  // test/sandbox override
               std::error_code ec;
               fs::create_directories(dir, ec);
               std::string title = a.value("title", "");
               std::string safe;
               for (char c : title) if (std::isalnum((unsigned char)c) || c == ' ' || c == '-' || c == '_') safe += c;
               std::time_t t = std::time(nullptr);
               std::tm tm{};
               localtime_r(&t, &tm);
               char stamp[64];
               std::strftime(stamp, sizeof(stamp), "%Y-%m-%d", &tm);
               fs::path file = dir / ((safe.empty() ? std::string("Notes ") + stamp : safe) + ".txt");
               std::ofstream f(file, std::ios::app | std::ios::binary);
               if (!f) return "Error: cannot write the note";
               char hm[32];
               std::strftime(hm, sizeof(hm), "[%H:%M] ", &tm);
               f << hm << text << "\n";
               return "Saved note to " + file.string();
           },
           nullptr});

    r.add({"run_shell",
           "Run a shell command (sh -c) and return its output. Use only when no dedicated tool fits. The user must approve it first.",
           schema_object({{"command", prop_string("The shell command")}}, {"command"}), Tier::Confirm,
           [](const json& a) -> std::string {
               std::string cmd = a.value("command", "");
               if (trim(cmd).empty()) return "Error: empty command";
               auto res = run({"sh", "-c", cmd}, {}, 20000, 3000);
               if (!res.started) return "Error: could not start the shell";
               std::string out = res.output.empty() ? "(no output)" : res.output;
               if (res.timed_out) return "Timed out after 20 s. Partial output:\n" + out;
               return (res.exit_code ? "Exit code " + std::to_string(res.exit_code) + "\n" : "") + out;
           },
           [](const json& a) { return "Run shell command:\n" + clip_str(a.value("command", ""), 400); },
           [](const json& a) { return is_readonly_shell(a.value("command", "")); }});
}

}  // namespace vc::tools::uniximpl
