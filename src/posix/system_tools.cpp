// Tool logic shared by the Linux and macOS system backends. See system_tools.h.
#include "posix/system_tools.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <thread>

#include "util.h"

namespace vc::tools::uniximpl {

// ---- delayed power action --------------------------------------------------------------------------------------

namespace {
std::mutex g_action_mu;
unsigned long long g_action_generation = 0;
bool g_action_pending = false;
}  // namespace

void schedule_action(int delay_ms, std::function<void()> fn) {
    unsigned long long mine;
    {
        std::lock_guard<std::mutex> lk(g_action_mu);
        mine = ++g_action_generation;  // replaces one already pending
        g_action_pending = true;
    }
    std::thread([mine, delay_ms, fn = std::move(fn)] {
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
        {
            std::lock_guard<std::mutex> lk(g_action_mu);
            if (mine != g_action_generation || !g_action_pending) return;
            g_action_pending = false;
        }
        fn();
    }).detach();
}

bool cancel_action() {
    std::lock_guard<std::mutex> lk(g_action_mu);
    if (!g_action_pending) return false;
    g_action_pending = false;
    ++g_action_generation;
    return true;
}

// ---- DDC/CI ----------------------------------------------------------------------------------------------------

namespace {
// The checksum covers the destination address (0x6E), which the I2C layer sends itself.
std::vector<uint8_t> ddc_message(std::vector<uint8_t> m) {
    uint8_t sum = 0x6E;
    for (uint8_t b : m) sum ^= b;
    m.push_back(sum);
    return m;
}
}  // namespace

std::vector<uint8_t> ddc_get_brightness_request() { return ddc_message({0x51, 0x82, 0x01, 0x10}); }

std::vector<uint8_t> ddc_set_brightness_request(int value) {
    const int v = std::clamp(value, 0, 0xFFFF);
    return ddc_message({0x51, 0x84, 0x03, 0x10, static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v & 0xFF)});
}

bool ddc_parse_brightness_reply(const uint8_t* d, size_t n, int& current, int& maximum) {
    // source, length, opcode 0x02, result, VCP code, type, max hi/lo, current hi/lo, checksum
    if (n < 11 || d[1] != 0x88 || d[2] != 0x02 || d[3] != 0x00 || d[4] != 0x10) return false;
    uint8_t sum = 0x50;
    for (size_t i = 0; i < 10; ++i) sum ^= d[i];
    if (sum != d[10]) return false;
    maximum = (d[6] << 8) | d[7];
    current = (d[8] << 8) | d[9];
    return maximum > 0;
}

// ---- tools -----------------------------------------------------------------------------------------------------

namespace {

using Backend = std::shared_ptr<const SystemBackend>;

bool is_number(const json& a, const char* k) { return a.contains(k) && a[k].is_number(); }
std::string str_arg(const json& a, const char* k, const std::string& fallback = "") {
    return a.contains(k) && a[k].is_string() ? a[k].get<std::string>() : fallback;
}

int target_percent(const json& a, int current) {
    const double t = is_number(a, "level") ? a["level"].get<double>() : current + a["delta"].get<double>();
    return static_cast<int>(std::lround(std::clamp(t, 0.0, 100.0)));
}

std::string brightness(const SystemBackend& b, const json& a) {
    const bool change = is_number(a, "level") || is_number(a, "delta");
    auto screens = b.screens();
    if (screens.empty())
        return "Error: no display here allows brightness control (on a desktop monitor, enable DDC/CI in its on-screen menu)";
    std::stable_sort(screens.begin(), screens.end(), [](const Screen& x, const Screen& y) { return !x.builtin && y.builtin; });
    std::string out;
    int monitor = 0;
    for (const auto& s : screens) {
        int pct = s.percent;
        const std::string label = s.builtin ? std::string("Built-in screen") : "Monitor " + std::to_string(++monitor);
        if (change) {
            const int want = target_percent(a, pct);
            if (s.set && s.set(want)) pct = want;
            else out += "(" + label + " rejected the change) ";
        }
        out += label + " brightness " + std::to_string(pct) + "%. ";
    }
    return trim(out);
}

std::string radio_report(const SystemBackend& b, const std::string& kind) {
    std::vector<Radio> radios;
    if (const std::string err = b.radios(radios); !err.empty()) return err;
    std::string out;
    for (const auto& r : radios)
        if (kind.empty() || r.kind == kind)
            out += std::string(r.kind == "wifi" ? "Wi-Fi" : "Bluetooth") + " is " + (r.on ? "on" : "off") + ". ";
    if (out.empty()) return "Error: this " + b.machine + " has no " + (kind.empty() ? "Wi-Fi or Bluetooth" : kind) + " radio";
    return trim(out);
}

std::string list_outputs(const SystemBackend& b) {
    std::vector<AudioOutput> v;
    if (const std::string err = b.outputs(v); !err.empty()) return err;
    std::string out;
    for (const auto& d : v) out += d.name + (d.is_default ? "  (current)" : "") + "\n";
    return out.empty() ? "Error: no audio output device" : out;
}

std::string switch_output(const SystemBackend& b, const json& a) {
    const std::string q = to_lower(trim(str_arg(a, "name")));
    if (q.empty()) return "Error: which device? Use list_audio_outputs";
    std::vector<AudioOutput> all, hits;
    if (const std::string err = b.outputs(all); !err.empty()) return err;
    for (const auto& d : all)
        if (to_lower(d.name).find(q) != std::string::npos) hits.push_back(d);
    if (hits.empty()) return "Error: no output device matches '" + q + "'. Available:\n" + list_outputs(b);
    if (hits.size() > 1) {
        std::string names;
        for (const auto& d : hits) names += "\n" + d.name;
        return "Error: several devices match, be more specific:" + names;
    }
    if (const std::string err = b.set_output(hits[0].id); !err.empty()) return err;
    all.clear();
    b.outputs(all);
    for (const auto& d : all)
        if (d.id == hits[0].id && d.is_default) return "Audio output is now " + d.name;
    return "Error: the audio output did not switch";
}

std::string stream_line(const AppStream& s) {
    return s.app + ": " + std::to_string(s.percent) + "%" + (s.muted ? " (muted)" : "");
}

// One line per distinct app state (an app often has several streams).
void add_line(std::string& out, const std::string& line) {
    if (("\n" + out).find("\n" + line + "\n") == std::string::npos) out += line + "\n";
}

std::string app_volume(const SystemBackend& b, const json& a) {
    std::string q = to_lower(trim(str_arg(a, "app")));
    if (q.size() > 4 && q.substr(q.size() - 4) == ".exe") q.resize(q.size() - 4);
    if (q.empty()) return "Error: which app?";
    const bool change = is_number(a, "level") || is_number(a, "delta");
    const std::string mute = str_arg(a, "mute");
    if (!change && mute.empty()) return "Error: give level, delta or mute";
    std::vector<AppStream> streams;
    if (const std::string err = b.app_streams(streams); !err.empty()) return err;
    std::string out;
    for (auto& s : streams) {
        if (to_lower(s.app).find(q) == std::string::npos) continue;
        const int level = change ? target_percent(a, s.percent) : -1;
        const int m = mute == "mute" ? 1 : mute == "unmute" ? 0 : -1;
        if (const std::string err = b.set_app_stream(s, level, m); !err.empty()) return err;
        if (level >= 0) s.percent = level;
        if (m >= 0) s.muted = m == 1;
        add_line(out, stream_line(s));
    }
    return out.empty() ? "Error: '" + q + "' is not playing audio right now (see list_app_volumes)" : out;
}

std::string dark_mode(const SystemBackend& b, const json& a) {
    const std::string act = str_arg(a, "action", "status");
    if (act != "status" && act != "on" && act != "off" && act != "toggle") return "Error: unknown action";
    bool dark = false;
    const std::string read_err = b.dark(dark);
    if (act == "status" || act == "toggle") {
        if (!read_err.empty()) return read_err;
        if (act == "status") return std::string("Dark mode is ") + (dark ? "on" : "off");
    }
    const bool want = act == "on" ? true : act == "off" ? false : !dark;
    if (const std::string err = b.set_dark(want); !err.empty()) return err;
    return std::string("Dark mode is ") + (want ? "on" : "off");
}

std::string power_action(const SystemBackend& b, const Backend& keep, const json& a) {
    const std::string act = str_arg(a, "action");
    if (act != "sleep" && act != "hibernate" && act != "shutdown" && act != "restart" && act != "cancel")
        return "Error: unknown power action";
    if (act == "cancel") return cancel_action() ? "Cancelled the shutdown" : "Error: no shutdown is pending";
    if (const std::string err = b.power_check(act); !err.empty()) return err;
    if (act == "sleep" || act == "hibernate") {
        const std::string err = b.power(act);
        return err.empty() ? "Going to " + act : err;
    }
    // Apps are asked to close rather than killed, so unsaved work can still block it; a delay to say "cancel".
    schedule_action(b.power_delay_ms, [keep, act] {
        if (const std::string err = keep->power(act); !err.empty()) log("power_action %s: %s", act.c_str(), err.c_str());
    });
    return std::string(act == "restart" ? "Restarting" : "Shutting down") + " in " + std::to_string(b.power_delay_ms / 1000) +
           " seconds";
}

}  // namespace

void register_system_tools(Registry& r, SystemBackend backend) {
    const Backend b = std::make_shared<const SystemBackend>(std::move(backend));

    r.add({"get_volume", "Get the current system volume and mute state.", schema_object(json::object()), Tier::Safe,
           [b](const json&) -> std::string {
               VolumeState st;
               if (const std::string err = b->volume(st); !err.empty()) return err;
               return volume_status_text(st);
           },
           nullptr});

    r.add({"set_volume",
           "Set the system volume to an absolute level (0-100) or change it relatively. Use `delta` for 'a bit louder/quieter' (e.g. +10 / -10).",
           schema_object({{"level", prop_int("Absolute volume 0-100")}, {"delta", prop_int("Relative change, -100 to 100")}}),
           Tier::Safe,
           [b](const json& a) -> std::string {
               VolumeState st;
               if (const std::string err = b->volume(st); !err.empty()) return err;
               if (!is_number(a, "level") && !is_number(a, "delta")) return "Error: give either level or delta";
               const int t = target_percent(a, st.percent);
               if (const std::string err = b->set_volume(t); !err.empty()) return err;
               st.percent = t;
               if (t > 0 && st.muted && b->set_mute(false).empty()) st.muted = false;
               return volume_status_text(st);
           },
           nullptr});

    r.add({"toggle_mute", "Mute, unmute or toggle mute of the system audio.",
           schema_object({{"action", prop_enum("mute, unmute or toggle (default toggle)", {"mute", "unmute", "toggle"})}}),
           Tier::Safe,
           [b](const json& a) -> std::string {
               VolumeState st;
               if (const std::string err = b->volume(st); !err.empty()) return err;
               const std::string act = str_arg(a, "action", "toggle");
               const bool want = act == "mute" ? true : act == "unmute" ? false : !st.muted;
               if (const std::string err = b->set_mute(want); !err.empty()) return err;
               return want ? "Muted" : "Unmuted";
           },
           nullptr});

    r.add({"media_control", "Control media playback: play/pause, next track, previous track or stop.",
           schema_object({{"action", prop_enum("Playback action", {"play_pause", "next", "previous", "stop"})}}, {"action"}),
           Tier::Safe,
           [b](const json& a) -> std::string {
               const std::string act = str_arg(a, "action");
               if (act != "play_pause" && act != "next" && act != "previous" && act != "stop")
                   return "Unknown action '" + act + "'";
               return b->media(act);
           },
           nullptr});

    r.add({"lock_screen", "Lock this " + b->machine + "'s session (requires the user's confirmation).",
           schema_object(json::object()), Tier::Confirm,
           [b](const json&) -> std::string {
               const std::string err = b->lock();
               return err.empty() ? "Locked" : err;
           },
           [b](const json&) { return "Lock this " + b->machine; }});

    if (b->screens) {
        r.add({"get_brightness", "Get the screen brightness.", schema_object(json::object()), Tier::Safe,
               [b](const json&) { return brightness(*b, json::object()); }, nullptr});
        r.add({"set_brightness", "Set screen brightness (0-100), or change it relatively with delta.",
               schema_object({{"level", prop_int("Absolute 0-100")}, {"delta", prop_int("Relative change")}}), Tier::Safe,
               [b](const json& a) -> std::string {
                   if (!is_number(a, "level") && !is_number(a, "delta")) return "Error: give either level or delta";
                   return brightness(*b, a);
               },
               nullptr});
    }

    if (b->radios && b->set_radio) {
        r.add({"get_radios", "Report whether Wi-Fi and Bluetooth are on.", schema_object(json::object()), Tier::Safe,
               [b](const json&) { return radio_report(*b, ""); }, nullptr});
        r.add({"set_radio", "Turn Wi-Fi or Bluetooth on or off.",
               schema_object({{"radio", prop_enum("Which radio", {"wifi", "bluetooth"})}, {"on", {{"type", "boolean"}}}},
                             {"radio", "on"}),
               Tier::Confirm,
               [b](const json& a) -> std::string {
                   const std::string k = str_arg(a, "radio");
                   if ((k != "wifi" && k != "bluetooth") || !a.contains("on") || !a["on"].is_boolean())
                       return "Error: give radio and on";
                   if (const std::string err = b->set_radio(k, a["on"].get<bool>()); !err.empty()) return err;
                   return std::string(k == "wifi" ? "Wi-Fi" : "Bluetooth") + " is " + (a["on"].get<bool>() ? "on" : "off") + ".";
               },
               [](const json& a) {
                   return str_arg(a, "radio") == "wifi"
                              ? std::string("Turn Wi-Fi off (cloud AI and downloads stop working)")
                              : std::string("Turn Bluetooth off (Bluetooth mice, keyboards and headsets disconnect)");
               },
               [](const json& a) { return a.contains("on") && a["on"].is_boolean() && a["on"].get<bool>(); }});
    }

    if (b->outputs && b->set_output) {
        r.add({"list_audio_outputs", "List speakers/headphones and which one is in use.", schema_object(json::object()),
               Tier::Safe, [b](const json&) { return list_outputs(*b); }, nullptr});
        r.add({"set_audio_output", "Switch sound to another output device (speakers, headset...).",
               schema_object({{"name", prop_string("Part of the device name")}}, {"name"}), Tier::Moderate,
               [b](const json& a) { return switch_output(*b, a); }, nullptr});
    }

    if (b->app_streams && b->set_app_stream) {
        r.add({"list_app_volumes", "List apps that are playing audio and their volume.", schema_object(json::object()),
               Tier::Safe,
               [b](const json&) -> std::string {
                   std::vector<AppStream> streams;
                   if (const std::string err = b->app_streams(streams); !err.empty()) return err;
                   std::string out;
                   for (const auto& s : streams) add_line(out, stream_line(s));
                   return out.empty() ? "No apps are using audio" : out;
               },
               nullptr});
        r.add({"set_app_volume", "Change the volume or mute of one app only.",
               schema_object({{"app", prop_string("App name, e.g. spotify")},
                              {"level", prop_int("Absolute 0-100")},
                              {"delta", prop_int("Relative change")},
                              {"mute", prop_enum("Mute or unmute", {"mute", "unmute"})}},
                             {"app"}),
               Tier::Safe, [b](const json& a) { return app_volume(*b, a); }, nullptr});
    }

    if (b->dark && b->set_dark) {
        r.add({"dark_mode", "Check or switch dark mode.",
               schema_object({{"action", prop_enum("status, on, off or toggle", {"status", "on", "off", "toggle"})}}, {"action"}),
               Tier::Safe, [b](const json& a) { return dark_mode(*b, a); }, nullptr});
    }

    if (b->power && b->power_check) {
        r.add({"power_action", "Sleep, hibernate, shut down or restart this " + b->machine + ", or cancel a pending shutdown.",
               schema_object({{"action", prop_enum("Power action", {"sleep", "hibernate", "shutdown", "restart", "cancel"})}},
                             {"action"}),
               Tier::Confirm, [b](const json& a) { return power_action(*b, b, a); },
               [b](const json& a) {
                   const std::string act = str_arg(a, "action");
                   const std::string secs = std::to_string(b->power_delay_ms / 1000);
                   if (act == "shutdown") return "Shut down this " + b->machine + " in " + secs + " seconds";
                   if (act == "restart") return "Restart this " + b->machine + " in " + secs + " seconds";
                   return "Put this " + b->machine + " to " + std::string(act == "hibernate" ? "hibernation" : "sleep") + " now";
               },
               [](const json& a) { return str_arg(a, "action") == "cancel"; }});
    }
}

}  // namespace vc::tools::uniximpl
