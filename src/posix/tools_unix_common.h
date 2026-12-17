#pragma once
// Shared helpers and pure logic for the macOS/Linux built-in tools (A11 tools-unix).
// Pure functions (argv building, output parsing, backend selection, matching) live here so they can be unit-tested
// headlessly; every shell-out goes through platform::run_process with separate argv elements.
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "tools/registry.h"

namespace vc::tools::uniximpl {

using json = nlohmann::json;

using Argv = std::vector<std::string>;

struct WindowEntry {
    std::string id;       // platform window id (hex on X11, empty on macOS)
    int pid = 0;
    std::string process;  // app / process name
    std::string title;
};

struct RunOut {
    bool started = false;
    bool timed_out = false;
    int exit_code = -1;
    std::string output;
    bool ok() const { return started && !timed_out && exit_code == 0; }
};

// Runs a helper program (argv[0] resolved through PATH). Never uses a shell unless argv itself is sh -c with a
// constant script and user data passed separately.
RunOut run(const Argv& argv, const std::string& in = {}, int timeout_ms = 8000, size_t max_output = 64 * 1024);
std::string find_in_path(const std::string& name, const std::string& path_env);
bool command_on_path(const std::string& name);
std::string clip_str(const std::string& s, size_t n);
std::string trim_nl(std::string s);
Argv build_detached(const std::string& program, const std::vector<std::string>& args = {});

// Desktop session detection.
enum class Session { NoSession, X11Desktop, WaylandDesktop };
Session detect_session(const std::string& wayland_display, const std::string& session_type, const std::string& display);
Session current_session();

// Window matching with the same scoring as the Windows find_window().
int window_match_score(const std::string& query, const std::string& title, const std::string& process);
int find_window_index(const std::vector<WindowEntry>& windows, const std::string& query);
std::vector<WindowEntry> matching_windows(const std::vector<WindowEntry>& windows, const std::string& query);
std::string format_window_list(const std::vector<WindowEntry>& windows, size_t limit = 25);

// Hotkey parsing (same accepted tokens as the Windows press_hotkey; a few extra aliases for cmd/super/option).
struct Hotkey {
    std::vector<std::string> mods;  // canonical order of appearance: ctrl, shift, alt, meta
    std::string key;                // canonical key name; empty if only modifiers were given
    std::string error;
};
Hotkey parse_hotkey(const std::string& spec);

struct ScrollSpec {
    std::string direction = "down";
    int amount = 3;
};
ScrollSpec parse_scroll(const json& args);

// Volume backends.
enum class VolumeBackend { Unknown, Wpctl, Pactl, Amixer };
VolumeBackend choose_volume_backend(bool wpctl, bool pactl, bool amixer);
struct VolumeState {
    int percent = 0;
    bool muted = false;
    bool ok = false;
};
VolumeState parse_wpctl_volume(const std::string& out);
VolumeState parse_pactl_volume(const std::string& volume_out, const std::string& mute_out);
VolumeState parse_amixer_volume(const std::string& out);
VolumeState parse_mac_volume(const std::string& volume_out, const std::string& mute_out);
Argv build_volume_get(VolumeBackend b);
Argv build_volume_get_mute(VolumeBackend b);  // empty when one command returns both
Argv build_volume_set(VolumeBackend b, int percent);
Argv build_volume_mute(VolumeBackend b, bool mute);
std::string volume_status_text(const VolumeState& st);

// Media keys.
std::string playerctl_verb(const std::string& action);
std::string x11_media_keysym(const std::string& action);

// Clipboard backends (Linux).
enum class ClipboardBackend { Unknown, Wl, Xclip, Xsel };
ClipboardBackend choose_clipboard_backend(bool wayland, bool wl, bool xclip, bool xsel);
Argv build_clipboard_get(ClipboardBackend b);
Argv build_clipboard_set(ClipboardBackend b);

// Key names for X11 (XStringToKeysym names).
std::string x11_keysym_for_key(const std::string& canonical_key);
std::string x11_modifier_keysym(const std::string& canonical_mod);

// macOS System Events window list parsing ("process\ttitle" per line; defined in src/mac/tools_mac.mm).
std::vector<WindowEntry> parse_mac_window_list(const std::string& out);

// Linux window-manager / desktop text parsing.
std::vector<WindowEntry> parse_wmctrl_lp(const std::string& out);
std::map<int, std::string> parse_ps_comm(const std::string& out);
Argv build_ps_comm(const std::vector<int>& pids);
std::string parse_xprop_active_window(const std::string& out);
bool parse_net_workarea(const std::string& out, int* x, int* y, int* w, int* h);
bool parse_display_geometry(const std::string& out, int* w, int* h);
std::vector<std::string> split_desktop_exec(const std::string& exec_line);
std::string desktop_file_for(const std::string& query, const std::vector<std::string>& desktop_files);

// Read-only allowlist for run_shell auto-approval (single command, no shell syntax).
bool is_readonly_shell(const std::string& cmd);

// Tool registration.
void register_unix_common_tools(Registry& r);
void register_unix_app_tools(Registry& r);
void register_unix_system_tools(Registry& r);
void register_unix_input_tools(Registry& r);

}  // namespace vc::tools::uniximpl
