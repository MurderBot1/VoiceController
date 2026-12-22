// Headless tests for the macOS/Linux built-in tools: registration parity with the Windows tool set, argv building,
// output parsing, backend detection and the read-only shell allowlist. No test touches real apps, clipboard or tools.
#ifndef _WIN32

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#ifdef __APPLE__
#include <ApplicationServices/ApplicationServices.h>
#endif

#include "posix/tools_unix_common.h"
#include "test.h"
#include "tools/builtin.h"
#include "tools/registry.h"
#include "util.h"

using namespace vc;
using namespace vc::tools;
using namespace vc::tools::uniximpl;
namespace fs = std::filesystem;

#ifdef __APPLE__
namespace vc::tools::uniximpl {
std::string mac_app_alias(const std::string&);
Argv build_mac_open_app_argv(const std::string&);
Argv build_mac_set_volume_argv(int);
Argv build_mac_set_mute_argv(bool);
Argv build_mac_lock_argv();
std::vector<WindowEntry> parse_mac_window_list(const std::string&);
int mac_keycode_for(const std::string&, uint32_t*);
int mac_media_key_for(const std::string&);
void mac_scroll_values(const ScrollSpec&, int32_t*, int32_t*);
}  // namespace vc::tools::uniximpl
#endif
#ifdef __linux__
namespace vc::tools::uniximpl {
Argv build_linux_lock_argv(bool, bool);
}
#endif

namespace {
bool has(const Argv& a, const std::string& s) { return std::find(a.begin(), a.end(), s) != a.end(); }
std::string jdump(const json& j) { return j.dump(); }
}  // namespace

TEST(unix_tools_registered_like_windows) {
    Registry reg;
    register_builtin_tools(reg);
    const char* names[] = {
        "open_app", "close_app", "list_windows", "focus_window", "window_action",
        "get_volume", "set_volume", "toggle_mute", "media_control", "get_system_stats", "lock_screen",
        "type_text", "press_hotkey", "scroll",
        "get_clipboard", "set_clipboard", "search_files", "read_file", "write_note",
        "open_url", "web_search", "run_shell", "create_skill",
    };
    for (auto* n : names) CHECK(reg.find(n) != nullptr);
    // Unique names: adding twice must not grow the registry (each tool registered exactly once).
    size_t count = reg.size();
    register_builtin_tools(reg);
    CHECK(reg.size() == count);
}

TEST(unix_tool_schemas_and_tiers_match_windows) {
    Registry reg;
    register_builtin_tools(reg);
    auto params = [&](const char* n) { return reg.find(n)->parameters; };
    auto tier = [&](const char* n) { return reg.find(n)->tier; };

    CHECK(jdump(params("set_volume")) ==
          jdump(schema_object({{"level", prop_int("Absolute volume 0-100")}, {"delta", prop_int("Relative change, -100 to 100")}})));
    CHECK(jdump(params("toggle_mute")) ==
          jdump(schema_object({{"action", prop_enum("mute, unmute or toggle (default toggle)", {"mute", "unmute", "toggle"})}})));
    CHECK(jdump(params("media_control")) ==
          jdump(schema_object({{"action", prop_enum("Playback action", {"play_pause", "next", "previous", "stop"})}}, {"action"})));
    CHECK(jdump(params("window_action")) ==
          jdump(schema_object({{"action", prop_enum("What to do", {"minimize", "maximize", "restore", "snap_left", "snap_right"})},
                               {"title", prop_string("Optional part of the window title; omit for the active window")}},
                              {"action"})));
    CHECK(jdump(params("scroll")) ==
          jdump(schema_object({{"direction", prop_enum("Scroll direction", {"up", "down", "left", "right"})},
                               {"amount", prop_int("Number of wheel notches (default 3)")}},
                              {"direction"})));
    CHECK(jdump(params("press_hotkey")) == jdump(schema_object({{"keys", prop_string("Keys joined with '+', e.g. ctrl+c")}}, {"keys"})));
    CHECK(jdump(params("type_text")) == jdump(schema_object({{"text", prop_string("The text to type")}}, {"text"})));
    CHECK(jdump(params("set_clipboard")) == jdump(schema_object({{"text", prop_string("Text to copy")}}, {"text"})));
    CHECK(jdump(params("read_file")) == jdump(schema_object({{"path", prop_string("Full path of the file")}}, {"path"})));
    CHECK(jdump(params("run_shell")) == jdump(schema_object({{"command", prop_string("The shell command")}}, {"command"})));
    CHECK(jdump(params("web_search")) ==
          jdump(schema_object({{"query", prop_string("What to search for")},
                               {"engine", prop_enum("Search site (default google)", {"google", "bing", "duckduckgo", "youtube"})}},
                              {"query"})));
    CHECK(params("close_app")["type"] == "object" && params("close_app")["required"][0] == "name" &&
          params("close_app")["properties"].contains("name"));
    CHECK(params("close_app")["properties"].size() == 1);
    CHECK(tier("type_text") == Tier::Confirm);
    CHECK(tier("press_hotkey") == Tier::Confirm);
    CHECK(tier("lock_screen") == Tier::Confirm);
    CHECK(tier("run_shell") == Tier::Confirm);
    CHECK(tier("read_file") == Tier::Moderate);
    CHECK(tier("close_app") == Tier::Moderate);
    CHECK(tier("open_app") == Tier::Safe);
    CHECK(tier("set_volume") == Tier::Safe);
    auto* lock = reg.find("lock_screen");
    CHECK(lock->describe && !lock->describe(json::object()).empty());
    auto* shell = reg.find("run_shell");
    CHECK(shell->describe && shell->describe({{"command", "ls"}}).find("ls") != std::string::npos);
    CHECK(shell->auto_approve && shell->auto_approve({{"command", "ls -la /tmp"}}));
    CHECK(shell->auto_approve && !shell->auto_approve({{"command", "rm -rf /"}}));
}

TEST(unix_find_in_path) {
    fs::path dir = fs::temp_directory_path() / "vc_tools_unix_path_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    fs::path exe = dir / "vc_fake_tool_x";
    { FILE* f = std::fopen(exe.string().c_str(), "wb"); if (f) { std::fputs("#!/bin/sh\n", f); std::fclose(f); } }
    chmod(exe.string().c_str(), 0755);
    fs::path plain = dir / "vc_fake_plain";
    { FILE* f = std::fopen(plain.string().c_str(), "wb"); if (f) { std::fputs("x", f); std::fclose(f); } }
    chmod(plain.string().c_str(), 0644);
    std::string p = "/nonexistent_dir_xyz:" + dir.string();
    CHECK(find_in_path("vc_fake_tool_x", p) == exe.string());
    CHECK(find_in_path("vc_fake_plain", p).empty());
    CHECK(find_in_path("vc_missing_tool_y", p).empty());
    CHECK(find_in_path("a/b", p).empty());
    CHECK(find_in_path("", p).empty());
    fs::remove_all(dir, ec);
}

TEST(unix_detect_session) {
    CHECK(detect_session("wayland-0", "", "wayland-0") == Session::WaylandDesktop);
    CHECK(detect_session("", "wayland", "") == Session::WaylandDesktop);
    CHECK(detect_session("", "", ":0") == Session::X11Desktop);
    CHECK(detect_session("", "x11", "") == Session::X11Desktop);
    CHECK(detect_session("", "", "") == Session::NoSession);
    CHECK(detect_session("", "tty", "") == Session::NoSession);
    // WAYLAND_DISPLAY wins over a leftover DISPLAY (XWayland).
    CHECK(detect_session("wayland-1", "x11", ":0") == Session::WaylandDesktop);
}

TEST(unix_window_matching) {
    CHECK(window_match_score("firefox", "Mozilla Firefox", "firefox") == 3);
    CHECK(window_match_score("FireFox", "Mozilla Firefox", "firefox") == 3);
    CHECK(window_match_score("mozilla firefox", "Mozilla Firefox", "firefox") == 3);
    CHECK(window_match_score("fire", "Mozilla Firefox", "firefox") == 2);
    CHECK(window_match_score("term", "~ - bash", "gnome-terminal") == 1);
    CHECK(window_match_score("zzz", "Mozilla Firefox", "firefox") == 0);
    std::vector<WindowEntry> ws = {
        {"0x1", 1, "code", "main.cpp - Visual Studio Code"},
        {"0x2", 2, "firefox", "Mozilla Firefox"},
        {"0x3", 3, "firefox", "Docs - Mozilla Firefox"},
        {"0x4", 4, "nautilus", "Home"},
    };
    int idx = find_window_index(ws, "firefox");
    CHECK(idx == 1);
    CHECK(find_window_index(ws, "mozilla") == 1);
    CHECK(find_window_index(ws, "docs") == 2);
    CHECK(find_window_index(ws, "nothing-matches") == -1);
    auto m = matching_windows(ws, "firefox");
    CHECK(m.size() == 2 && m[0].id == "0x2" && m[1].id == "0x3");
    auto m2 = matching_windows(ws, "mozilla");
    CHECK(m2.size() == 2);
    auto m3 = matching_windows(ws, "home");
    CHECK(m3.size() == 1 && m3[0].id == "0x4");
    std::vector<WindowEntry> many;
    for (int i = 0; i < 30; ++i) many.push_back({"0x" + std::to_string(i), i, "app", "Window " + std::to_string(i)});
    std::string list = format_window_list(many);
    CHECK(list.find("- Window 0 [app]\n") != std::string::npos);
    CHECK(list.find("Window 24 [app]") != std::string::npos);
    CHECK(list.find("Window 25 [app]") == std::string::npos);
    std::string long_title(100, 'x');
    auto clipped = format_window_list({{"0x9", 1, "app", long_title}});
    CHECK(clipped.find(std::string(70, 'x') + "... [app]") != std::string::npos);
    CHECK(format_window_list({}) == "No windows found");
}

TEST(unix_parse_hotkey) {
    Hotkey h = parse_hotkey("Ctrl+Shift+T");
    CHECK(h.error.empty() && h.key == "t" && h.mods.size() == 2 && h.mods[0] == "ctrl" && h.mods[1] == "shift");
    h = parse_hotkey("alt+tab");
    CHECK(h.error.empty() && h.key == "tab" && h.mods.size() == 1 && h.mods[0] == "alt");
    h = parse_hotkey("win+d");
    CHECK(h.error.empty() && h.key == "d" && h.mods.size() == 1 && h.mods[0] == "meta");
    h = parse_hotkey("cmd+space");
    CHECK(h.error.empty() && h.key == "space" && h.mods.size() == 1 && h.mods[0] == "meta");
    h = parse_hotkey("option+esc");
    CHECK(h.error.empty() && h.key == "escape" && h.mods[0] == "alt");
    h = parse_hotkey("enter");
    CHECK(h.error.empty() && h.key == "enter" && h.mods.empty());
    h = parse_hotkey("return");
    CHECK(h.error.empty() && h.key == "enter");
    h = parse_hotkey("f5");
    CHECK(h.error.empty() && h.key == "f5");
    h = parse_hotkey("f24");
    CHECK(h.error.empty() && h.key == "f24");
    h = parse_hotkey("f25");
    CHECK(!h.error.empty());
    h = parse_hotkey("ctrl+foo");
    CHECK(h.error.find("unknown key 'foo'") != std::string::npos);
    h = parse_hotkey("ctrl+shft+a");
    CHECK(h.error.find("unknown key 'shft'") != std::string::npos);
    h = parse_hotkey("");
    CHECK(h.error.find("no keys given") != std::string::npos);
    h = parse_hotkey("ctrl");
    CHECK(h.error.empty() && h.key.empty() && h.mods.size() == 1);
    h = parse_hotkey("prtsc");
    CHECK(h.error.empty() && h.key == "printscreen");
    h = parse_hotkey("pageup+pgdn");
    CHECK(h.error.empty() && h.key == "pagedown");
    h = parse_hotkey("super+shift+printscreen");
    CHECK(h.error.empty() && h.key == "printscreen" && h.mods.size() == 2);
}

TEST(unix_parse_scroll) {
    ScrollSpec s = parse_scroll(json::object());
    CHECK(s.direction == "down" && s.amount == 3);
    s = parse_scroll({{"direction", "up"}, {"amount", 7}});
    CHECK(s.direction == "up" && s.amount == 7);
    s = parse_scroll({{"direction", "left"}, {"amount", 0}});
    CHECK(s.direction == "left" && s.amount == 1);
    s = parse_scroll({{"direction", "right"}, {"amount", 500}});
    CHECK(s.direction == "right" && s.amount == 50);
    s = parse_scroll({{"direction", "sideways"}, {"amount", 4}});
    CHECK(s.direction == "down" && s.amount == 4);
}

TEST(unix_volume_backend_and_parsers) {
    CHECK(choose_volume_backend(true, true, true) == VolumeBackend::Wpctl);
    CHECK(choose_volume_backend(false, true, true) == VolumeBackend::Pactl);
    CHECK(choose_volume_backend(false, false, true) == VolumeBackend::Amixer);
    CHECK(choose_volume_backend(false, false, false) == VolumeBackend::Unknown);

    VolumeState st = parse_wpctl_volume("Volume: 0.42\n");
    CHECK(st.ok && st.percent == 42 && !st.muted);
    st = parse_wpctl_volume("Volume: 0.70 [MUTED]");
    CHECK(st.ok && st.percent == 70 && st.muted);
    CHECK(!parse_wpctl_volume("garbage").ok);

    st = parse_pactl_volume(
        "Volume: front-left: 65536 / 100% / 0.00 dB,   front-right: 32768 /  50% / -18.06 dB\n        balance 0.00\n",
        "Mute: no\n");
    CHECK(st.ok && st.percent == 100 && !st.muted);
    st = parse_pactl_volume("Volume: mono: 19661 /  30% / -31.37 dB\n", "Mute: yes\n");
    CHECK(st.ok && st.percent == 30 && st.muted);
    CHECK(!parse_pactl_volume("no volume here", "Mute: no").ok);
    CHECK(!parse_pactl_volume("Volume: front-left: no percent", "Mute: no").ok);
    CHECK(parse_pactl_volume("Volume: mono: 100% / 0 dB", "").ok);

    st = parse_amixer_volume(
        "Simple mixer control 'Master',0\n  Limits: Playback 0 - 65536\n  Front Left: Playback 32768 [75%] [on]\n  Front Right: Playback 32768 [75%] [off]\n");
    CHECK(st.ok && st.percent == 75 && st.muted);
    st = parse_amixer_volume("  Mono: Playback 13107 [20%] [-30.00dB] [on]\n");
    CHECK(st.ok && st.percent == 20 && !st.muted);
    CHECK(!parse_amixer_volume("no percent sign").ok);

    st = parse_mac_volume("55\n", "false\n");
    CHECK(st.ok && st.percent == 55 && !st.muted);
    st = parse_mac_volume(" 0 ", "true\n");
    CHECK(st.ok && st.percent == 0 && st.muted);
    CHECK(!parse_mac_volume("", "false").ok);
    CHECK(!parse_mac_volume("loud", "false").ok);
}

TEST(unix_volume_argv_builders) {
    Argv a = build_volume_get(VolumeBackend::Wpctl);
    CHECK(a.size() == 3 && a[0] == "wpctl" && a[1] == "get-volume" && a[2] == "@DEFAULT_AUDIO_SINK@");
    a = build_volume_get(VolumeBackend::Pactl);
    CHECK(has(a, "get-sink-volume") && has(a, "@DEFAULT_SINK@"));
    a = build_volume_get(VolumeBackend::Amixer);
    CHECK(a == (Argv{"amixer", "get", "Master"}));
    CHECK(build_volume_get(VolumeBackend::Unknown).empty());

    a = build_volume_get_mute(VolumeBackend::Pactl);
    CHECK(a == (Argv{"pactl", "get-sink-mute", "@DEFAULT_SINK@"}));
    CHECK(build_volume_get_mute(VolumeBackend::Wpctl).empty());
    CHECK(build_volume_get_mute(VolumeBackend::Amixer).empty());

    a = build_volume_set(VolumeBackend::Wpctl, 150);
    CHECK(a == (Argv{"wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", "100%"}));
    a = build_volume_set(VolumeBackend::Pactl, 30);
    CHECK(a == (Argv{"pactl", "set-sink-volume", "@DEFAULT_SINK@", "30%"}));
    a = build_volume_set(VolumeBackend::Amixer, -5);
    CHECK(a == (Argv{"amixer", "-q", "set", "Master", "0%"}));
    CHECK(build_volume_set(VolumeBackend::Unknown, 50).empty());

    CHECK(build_volume_mute(VolumeBackend::Wpctl, true) == (Argv{"wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "1"}));
    CHECK(build_volume_mute(VolumeBackend::Wpctl, false) == (Argv{"wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "0"}));
    CHECK(build_volume_mute(VolumeBackend::Pactl, true) == (Argv{"pactl", "set-sink-mute", "@DEFAULT_SINK@", "1"}));
    CHECK(build_volume_mute(VolumeBackend::Amixer, true) == (Argv{"amixer", "-q", "set", "Master", "mute"}));
    CHECK(build_volume_mute(VolumeBackend::Amixer, false) == (Argv{"amixer", "-q", "set", "Master", "unmute"}));
    CHECK(build_volume_mute(VolumeBackend::Unknown, true).empty());

    CHECK(volume_status_text({40, false, true}) == "Volume is 40%");
    CHECK(volume_status_text({0, true, true}) == "Volume is 0% (muted)");
}

TEST(unix_media_helpers) {
    CHECK(playerctl_verb("play_pause") == "play-pause");
    CHECK(playerctl_verb("next") == "next");
    CHECK(playerctl_verb("previous") == "previous");
    CHECK(playerctl_verb("stop") == "stop");
    CHECK(playerctl_verb("bogus").empty());
    CHECK(x11_media_keysym("play_pause") == "XF86AudioPlay");
    CHECK(x11_media_keysym("next") == "XF86AudioNext");
    CHECK(x11_media_keysym("previous") == "XF86AudioPrev");
    CHECK(x11_media_keysym("stop") == "XF86AudioStop");
    CHECK(x11_media_keysym("bogus").empty());
}

TEST(unix_clipboard_backends_and_argv) {
    CHECK(choose_clipboard_backend(true, true, true, true) == ClipboardBackend::Wl);
    CHECK(choose_clipboard_backend(false, true, true, true) == ClipboardBackend::Xclip);
    CHECK(choose_clipboard_backend(true, false, true, true) == ClipboardBackend::Xclip);
    CHECK(choose_clipboard_backend(false, false, false, true) == ClipboardBackend::Xsel);
    CHECK(choose_clipboard_backend(false, true, false, false) == ClipboardBackend::Wl);
    CHECK(choose_clipboard_backend(false, false, false, false) == ClipboardBackend::Unknown);

    CHECK(build_clipboard_get(ClipboardBackend::Wl) == (Argv{"wl-paste", "--no-newline"}));
    CHECK(build_clipboard_get(ClipboardBackend::Xclip) == (Argv{"xclip", "-selection", "clipboard", "-o"}));
    CHECK(build_clipboard_get(ClipboardBackend::Xsel) == (Argv{"xsel", "--clipboard", "--output"}));
    CHECK(build_clipboard_get(ClipboardBackend::Unknown).empty());
    // Set commands redirect streams via a constant shell script; user text goes over stdin, never in argv.
    Argv a = build_clipboard_set(ClipboardBackend::Wl);
    CHECK(a.size() == 3 && a[0] == "sh" && a[1] == "-c" && a[2].find("wl-copy") != std::string::npos);
    a = build_clipboard_set(ClipboardBackend::Xclip);
    CHECK(a.size() == 3 && a[2].find("xclip -selection clipboard") != std::string::npos);
    a = build_clipboard_set(ClipboardBackend::Xsel);
    CHECK(a.size() == 3 && a[2].find("xsel --clipboard --input") != std::string::npos);
    CHECK(build_clipboard_set(ClipboardBackend::Unknown).empty());
}

TEST(unix_x11_key_names) {
    CHECK(x11_keysym_for_key("enter") == "Return");
    CHECK(x11_keysym_for_key("escape") == "Escape");
    CHECK(x11_keysym_for_key("pageup") == "Prior");
    CHECK(x11_keysym_for_key("f12") == "F12");
    CHECK(x11_keysym_for_key("a") == "a");
    CHECK(x11_keysym_for_key("plus") == "plus");
    CHECK(x11_keysym_for_key("/") == "slash");
    CHECK(x11_keysym_for_key("=") == "equal");
    CHECK(x11_keysym_for_key("nonsense").empty());
    CHECK(x11_modifier_keysym("ctrl") == "Control_L");
    CHECK(x11_modifier_keysym("shift") == "Shift_L");
    CHECK(x11_modifier_keysym("alt") == "Alt_L");
    CHECK(x11_modifier_keysym("meta") == "Super_L");
    CHECK(x11_modifier_keysym("hyper").empty());
}

TEST(unix_parse_wmctrl_and_ps) {
    std::string out =
        "0x04600007  0  12345  hostname Mozilla Firefox\n"
        "0x04a00008 -1  23456  hostname  Terminal - bash \n"
        "0x05000001  0     1  hostname \n"
        "garbage line\n";
    auto ws = parse_wmctrl_lp(out);
    CHECK(ws.size() == 2);
    CHECK(ws[0].id == "0x04600007" && ws[0].pid == 12345 && ws[0].title == "Mozilla Firefox");
    CHECK(ws[1].id == "0x04a00008" && ws[1].pid == 23456 && ws[1].title == "Terminal - bash ");
    auto names = parse_ps_comm("12345 firefox\n  23456 gnome-terminal-\nbad\n");
    CHECK(names.size() == 2 && names[12345] == "firefox" && names[23456] == "gnome-terminal-");
    Argv a = build_ps_comm({12, 345});
    CHECK(a.size() == 5 && a[0] == "ps" && a[4] == "12,345");
    CHECK(build_ps_comm({}).empty());
}

TEST(unix_parse_xprop_and_geometry) {
    CHECK(parse_xprop_active_window("_NET_ACTIVE_WINDOW(WINDOW): window id # 0x3E00007\n") == "0x3e00007");
    CHECK(parse_xprop_active_window("_NET_ACTIVE_WINDOW: window id # 0x0").empty());
    CHECK(parse_xprop_active_window("nothing").empty());
    int x = -1, y = -1, w = -1, h = -1;
    CHECK(parse_net_workarea("_NET_WORKAREA(CARDINAL) = 0, 24, 1920, 1056, 0, 24, 1920, 1056\n", &x, &y, &w, &h));
    CHECK(x == 0 && y == 24 && w == 1920 && h == 1056);
    CHECK(!parse_net_workarea("_NET_WORKAREA = 0, 0", &x, &y, &w, &h));
    CHECK(!parse_net_workarea("no equals", &x, &y, &w, &h));
    CHECK(!parse_net_workarea("_NET_WORKAREA = 0, 0, 0, 100", &x, &y, &w, &h));
    int gw = 0, gh = 0;
    CHECK(parse_display_geometry("2560 1440\n", &gw, &gh) && gw == 2560 && gh == 1440);
    CHECK(!parse_display_geometry("not a size", &gw, &gh));
    CHECK(!parse_display_geometry("", &gw, &gh));
}

TEST(unix_desktop_entry_parsing) {
    auto tok = split_desktop_exec("firefox %u");
    CHECK(tok.size() == 1 && tok[0] == "firefox");
    tok = split_desktop_exec("/usr/bin/google-chrome-stable --new-window %U");
    CHECK(tok.size() == 2 && tok[0] == "/usr/bin/google-chrome-stable" && tok[1] == "--new-window");
    tok = split_desktop_exec("\"/opt/My App/bin/app\" --flag \"two words\" %F");
    CHECK(tok.size() == 3 && tok[0] == "/opt/My App/bin/app" && tok[1] == "--flag" && tok[2] == "two words");
    tok = split_desktop_exec("env WEBKIT_DISABLE_COMPOSITING_MODE=1 app %u");
    CHECK(tok.size() == 3 && tok[0] == "env");
    tok = split_desktop_exec("app %%");
    CHECK(tok.size() == 1);
    CHECK(split_desktop_exec("").empty());

    std::vector<std::string> files = {
        "/usr/share/applications/firefox.desktop",
        "/usr/share/applications/firefox-esr.desktop",
        "/usr/share/applications/org.mozilla.firefox.desktop",
        "/usr/share/applications/spotify.desktop",
        "/usr/share/applications/visual-studio-code.desktop",
        "/usr/share/applications/uninstall-firefox.desktop",
    };
    CHECK(desktop_file_for("firefox", files) == "/usr/share/applications/firefox.desktop");
    CHECK(desktop_file_for("FireFox", files) == "/usr/share/applications/firefox.desktop");
    CHECK(desktop_file_for("spotify", files) == "/usr/share/applications/spotify.desktop");
    CHECK(desktop_file_for("spot", files) == "/usr/share/applications/spotify.desktop");
    CHECK(desktop_file_for("visual studio code", files) == "/usr/share/applications/visual-studio-code.desktop");
    CHECK(desktop_file_for("uninstall-firefox", files) != "/usr/share/applications/uninstall-firefox.desktop");
    CHECK(desktop_file_for("no-such-app", files).empty());
    CHECK(desktop_file_for("", files).empty());
}

TEST(unix_detached_and_misc_helpers) {
    Argv a = build_detached("firefox", {"--new-window", "https://example.com"});
    CHECK(a.size() >= 5 && a[0] == "sh" && a[1] == "-c" && a[3] == "firefox" && has(a, "--new-window"));
    // The program and its arguments are positional parameters; the script itself is constant.
    CHECK(a[2].find("\"$0\"") != std::string::npos && a[2].find("\"$@\"") != std::string::npos);
    CHECK(build_detached("x").size() == 4);
    CHECK(trim_nl("hello\n") == "hello");
    CHECK(trim_nl("hello\r\n\n") == "hello");
    CHECK(trim_nl("hello") == "hello");
    CHECK(clip_str("abcdef", 5) == "abcde...");
    CHECK(clip_str("abc", 5) == "abc");
}

TEST(unix_readonly_shell_allowlist) {
    CHECK(is_readonly_shell("ls -la /tmp"));
    CHECK(is_readonly_shell("  df -h  "));
    CHECK(is_readonly_shell("cat /etc/os-release"));
    CHECK(is_readonly_shell("ps aux"));
    CHECK(is_readonly_shell("uname -a"));
    CHECK(is_readonly_shell("uptime"));
    CHECK(is_readonly_shell("date"));
    CHECK(is_readonly_shell("git status"));
    CHECK(is_readonly_shell("git log --oneline -5"));
    CHECK(is_readonly_shell("git branch"));
    CHECK(is_readonly_shell("systemctl status sshd"));
    CHECK(is_readonly_shell("systemctl is-active sshd"));
    CHECK(!is_readonly_shell(""));
    CHECK(!is_readonly_shell("   "));
    CHECK(!is_readonly_shell("rm -rf /"));
    CHECK(!is_readonly_shell("ls; rm -rf /"));
    CHECK(!is_readonly_shell("ls && rm x"));
    CHECK(!is_readonly_shell("ls | grep x"));
    CHECK(!is_readonly_shell("ls > out.txt"));
    CHECK(!is_readonly_shell("cat $(whoami)"));
    CHECK(!is_readonly_shell("cat `id`"));
    CHECK(!is_readonly_shell("echo hi\nrm -rf /"));
    CHECK(!is_readonly_shell("ls '/tmp/x'"));
    CHECK(!is_readonly_shell("/bin/ls"));
    CHECK(!is_readonly_shell("./ls"));
    CHECK(!is_readonly_shell("FOO=bar ls"));
    CHECK(!is_readonly_shell("date -s now"));
    CHECK(!is_readonly_shell("hostname evil"));
    CHECK(!is_readonly_shell("git branch -D feature"));
    CHECK(!is_readonly_shell("git push"));
    CHECK(!is_readonly_shell("systemctl restart sshd"));
    CHECK(!is_readonly_shell("sudo ls"));
    CHECK(!is_readonly_shell("ls ~"));
    CHECK(!is_readonly_shell("ls *"));
}

#ifdef __APPLE__
TEST(mac_tool_builders) {
    CHECK(mac_app_alias("Safari") == "Safari");
    CHECK(mac_app_alias("  vscode ") == "Visual Studio Code");
    CHECK(mac_app_alias("chrome") == "Google Chrome");
    CHECK(mac_app_alias("no-such-app").empty());
    CHECK(build_mac_open_app_argv("Notes") == (Argv{"open", "-a", "Notes"}));

    Argv a = build_mac_set_volume_argv(60);
    CHECK(a[0] == "osascript" && a[1] == "-e");
    CHECK(has(a, "set volume output volume 60"));
    CHECK(has(a, "set volume output muted false"));
    a = build_mac_set_volume_argv(0);
    CHECK(has(a, "set volume output volume 0"));
    CHECK(!has(a, "set volume output muted false"));
    CHECK(build_mac_set_mute_argv(true) == (Argv{"osascript", "-e", "set volume output muted true"}));
    CHECK(build_mac_set_mute_argv(false) == (Argv{"osascript", "-e", "set volume output muted false"}));
    CHECK(build_mac_lock_argv() == (Argv{"pmset", "displaysleepnow"}));

    auto ws = parse_mac_window_list("Safari\tApple - Start\nNotes\tShopping List\n\nBadLineNoTab\nFirefox\t\n  \tTab Only\n");
    CHECK(ws.size() == 2);
    CHECK(ws[0].process == "Safari" && ws[0].title == "Apple - Start");
    CHECK(ws[1].process == "Notes" && ws[1].title == "Shopping List");

    uint32_t flags = 0;
    CHECK(mac_keycode_for("a", &flags) == 0 && flags == 0);
    CHECK(mac_keycode_for("s", &flags) == 1);
    CHECK(mac_keycode_for("enter", &flags) == 36);
    CHECK(mac_keycode_for("tab", &flags) == 48);
    CHECK(mac_keycode_for("space", &flags) == 49);
    CHECK(mac_keycode_for("escape", &flags) == 53);
    CHECK(mac_keycode_for("f1", &flags) == 122);
    CHECK(mac_keycode_for("f12", &flags) == 111);
    CHECK(mac_keycode_for("f20", &flags) == 90);
    CHECK(mac_keycode_for("left", &flags) == 123);
    CHECK(mac_keycode_for("up", &flags) == 126);
    CHECK(mac_keycode_for("+", &flags) == 24 && flags == (uint32_t)kCGEventFlagMaskShift);
    CHECK(mac_keycode_for("plus", &flags) == 24);
    CHECK(mac_keycode_for("minus", &flags) == 27);
    CHECK(mac_keycode_for("printscreen", &flags) == 20 &&
          flags == (uint32_t)(kCGEventFlagMaskCommand | kCGEventFlagMaskShift));
    CHECK(mac_keycode_for("insert", &flags) == -1);
    CHECK(mac_keycode_for("f21", &flags) == -1);
    CHECK(mac_keycode_for("nonsense", &flags) == -1);

    CHECK(mac_media_key_for("play_pause") == 16);
    CHECK(mac_media_key_for("next") == 17);
    CHECK(mac_media_key_for("previous") == 18);
    CHECK(mac_media_key_for("stop") == -1);
    CHECK(mac_media_key_for("bogus") == -1);

    int32_t v = 0, h = 0;
    mac_scroll_values(parse_scroll({{"direction", "up"}, {"amount", 5}}), &v, &h);
    CHECK(v == 5 && h == 0);
    mac_scroll_values(parse_scroll({{"direction", "down"}, {"amount", 2}}), &v, &h);
    CHECK(v == -2 && h == 0);
    mac_scroll_values(parse_scroll({{"direction", "left"}, {"amount", 4}}), &v, &h);
    CHECK(v == 0 && h == -4);
    mac_scroll_values(parse_scroll({{"direction", "right"}, {"amount", 4}}), &v, &h);
    CHECK(v == 0 && h == 4);
}
#endif

#ifdef __linux__
TEST(linux_lock_argv) {
    CHECK(build_linux_lock_argv(true, true) == (Argv{"loginctl", "lock-session"}));
    CHECK(build_linux_lock_argv(false, true) == (Argv{"xdg-screensaver", "lock"}));
    CHECK(build_linux_lock_argv(false, false).empty());
}
#endif

#endif  // !_WIN32
