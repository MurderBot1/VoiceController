#include "tools/capture_tools.h"

#include <windows.h>
#include <shellapi.h>

#include <cmath>

#include "tools/builtin.h"
#include "tools/cancel.h"
#include "tools/capture_win.h"
#include "util.h"

namespace vc::tools {
namespace capture {
namespace {
namespace cap = vc::capture;

Outcome fail(const std::string& title, const std::string& why) { return {false, 0, title, why}; }

std::string str(const json& a, const char* k) {
    if (!a.is_object() || !a.contains(k)) return {};
    if (a[k].is_number_integer()) return std::to_string(a[k].get<long long>());  // models send monitor: 2
    return a[k].is_string() ? trim(a[k].get<std::string>()) : std::string();
}

bool flag(const json& a, const char* k, bool fallback) {
    if (!a.is_object() || !a.contains(k)) return fallback;
    if (a[k].is_boolean()) return a[k].get<bool>();
    return a[k].is_string() ? to_lower(a[k].get<std::string>()) == "true" : fallback;
}

bool target_of(const json& a, const std::atomic<bool>* cancel, cap::Target& out, std::string& error) {
    cap::TargetRequest r{str(a, "target"), to_lower(str(a, "monitor")), str(a, "window")};
    return cap::resolve_target(r, cancel, out, error);
}

std::string length(double seconds) {
    const long long s = std::llround(seconds);
    return s < 60 ? std::to_string(s) + " s" : std::to_string(s / 60) + " min " + std::to_string(s % 60) + " s";
}

Outcome finished(const cap::Finished& f) {
    if (f.path.empty()) return fail("Recording failed", f.reason.empty() ? "nothing was saved" : f.reason);
    std::string m = "Saved " + length(f.seconds) + " to " + narrow(f.path.wstring());
    if (!f.reason.empty()) m += " (" + f.reason + ")";
    return {true, f.id, "Recording saved", m};
}

Outcome shoot(const json& a, const std::atomic<bool>* cancel) {
    cap::Target t;
    std::string error;
    if (!target_of(a, cancel, t, error)) return fail("Screenshot failed", error);
    const bool copy = flag(a, "copy_to_clipboard", false);
    const auto shot = cap::screenshot(t, copy);
    if (shot.path.empty()) return fail("Screenshot failed", shot.error);
    std::string m = "Screenshot of " + t.label + " saved to " + narrow(shot.path.wstring());
    if (copy) m += shot.copied ? " and copied to the clipboard" : " (the clipboard was busy, so it was not copied)";
    return {true, 0, "Screenshot saved", m};
}

Outcome record(const json& a, const std::atomic<bool>* cancel) {
    if (cap::recording()) return fail("Already recording", "Say \"stop recording\" first.");
    cap::Target t;
    std::string error;
    if (!target_of(a, cancel, t, error)) return fail("Could not record", error);
    cap::RecordOptions o;
    if (a.is_object() && a.contains("duration_seconds") && a["duration_seconds"].is_number())
        o.duration_s = (int)std::clamp(a["duration_seconds"].get<double>(), 0.0, (double)cap::kAbsoluteMaxSeconds);
    o.system_audio = flag(a, "system_audio", true);
    o.microphone = flag(a, "microphone", false);
    const auto s = cap::start_recording(t, o);
    if (!s.id) return fail("Could not record", s.error);
    std::string m = "Recording " + t.label + (o.duration_s ? " for " + length(o.duration_s) : std::string()) +
                    (o.microphone ? " with the microphone" : "") + " to " + narrow(s.path.wstring());
    if (!s.note.empty()) m += " (without sound from " + s.note + ")";
    return {true, s.id, "Recording", m};
}

Outcome stop(int id) {
    const auto f = cap::stop_recording(id);
    if (!f.id) return fail("Not recording", "There is no recording to stop.");
    return finished(f);
}

Outcome open_last(const std::string& kind) {
    const auto p = cap::last_capture(kind.empty() ? "any" : kind);
    if (p.empty()) return fail("Nothing to open", "There is no capture yet.");
    // Opened with the program the user has chosen for pictures or videos.
    const auto r = (INT_PTR)ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (r <= 32) return fail("Could not open", narrow(p.wstring()));
    return {true, 0, "Opened", narrow(p.wstring())};
}

std::string text(const Outcome& o) { return o.ok ? o.message : "Error: " + o.message; }

}  // namespace

Host windows_host() {
    Host h;
    h.screenshot = shoot;
    h.record = record;
    h.stop = stop;
    h.recording = [] { return cap::recording(); };
    h.open_last = open_last;
    h.set_notify = [](Notify n) {
        if (!n) { cap::set_notify({}); return; }
        cap::set_notify([n](const cap::Finished& f) { n(finished(f)); });
    };
    h.shutdown = [] { cap::shutdown(); };
    return h;
}

}  // namespace capture

// Moderate tier: they run at once and the HUD shows them; routines that run unattended skip them (not Safe).
void register_capture_tools(Registry& r) {
    using namespace capture;
    const json target = prop_enum("monitor = a whole screen (default: the one with the active window), window, or "
                                  "region (the user drags a rectangle)",
                                  {"monitor", "window", "region"});
    const json monitor = prop_string("Monitor: number from the left starting at 1, or left, right, primary, other.");
    const json window = prop_string("Part of the window's title or program name; omit for the active window.");

    r.add({"screenshot",
           "Take a screenshot, save it as a PNG in Pictures\\VoiceController and optionally copy it to the clipboard. This is "
           "the built-in way to take screenshots: never open Snipping Tool or press Print Screen for it.",
           schema_object({{"target", target}, {"monitor", monitor}, {"window", window},
                          {"copy_to_clipboard", {{"type", "boolean"}, {"description", "Also put it on the clipboard."}}}}),
           Tier::Moderate, [](const json& a) { return text(shoot(a, t_cancel)); }});
    r.add({"screen_record",
           "Start recording the screen to an MP4 in Videos\\VoiceController (built in; no other program is used). It keeps "
           "recording until stop_recording, the Stop button, duration_seconds or the 30 minute limit.",
           schema_object({{"target", target}, {"monitor", monitor}, {"window", window},
                          {"duration_seconds", prop_int("Stop by itself after this many seconds.")},
                          {"system_audio", {{"type", "boolean"}, {"description", "Record what the PC plays (default true)."}}},
                          {"microphone", {{"type", "boolean"}, {"description", "Record the microphone (default false; only "
                                                                               "when the user asks for it)."}}}}),
           Tier::Moderate, [](const json& a) { return text(record(a, t_cancel)); }});
    r.add({"stop_recording", "Stop the screen recording started by screen_record and save the video (not for stop_watching).",
           schema_object(json::object()), Tier::Safe, [](const json&) { return text(stop(0)); }});
    r.add({"open_last_capture", "Open the newest screenshot or screen recording.",
           schema_object({{"kind", prop_enum("Which kind (default any)", {"any", "screenshot", "recording"})}}), Tier::Moderate,
           [](const json& a) { return text(open_last(str(a, "kind"))); }});
}

}  // namespace vc::tools
