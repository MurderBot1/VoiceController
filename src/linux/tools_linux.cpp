// Linux built-in tools (A11 tools-unix): volume (wpctl/pactl/amixer), media keys (playerctl/xdotool) and lock screen.
// Windows, apps and input are in desktop_linux.cpp; pure builders/parsers live in tools_unix_common.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

#include "posix/tools_unix_common.h"
#include "tools/builtin.h"
#include "util.h"

namespace vc::tools {
namespace {
using namespace uniximpl;

std::string env_str(const char* k) {
    const char* v = std::getenv(k);
    return v ? std::string(v) : std::string();
}

bool have_x11_display() { return !env_str("DISPLAY").empty(); }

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

// ---------------------------------------------------------------------------------------------------------------
// Tool registration
// ---------------------------------------------------------------------------------------------------------------

namespace uniximpl {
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
}  // namespace uniximpl

}  // namespace vc::tools
