#pragma once
// Screen recording (Windows.Graphics.Capture -> Media Foundation H.264/AAC MP4, WASAPI audio) and screenshots (WIC PNG),
// all inside this process. Coordinates are physical virtual-screen pixels.
#include <windows.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>

namespace vc::capture {

struct Target {
    enum class Kind { Monitor, Window, Region };
    Kind kind = Kind::Monitor;
    HMONITOR monitor = nullptr;  // Monitor, Region: the monitor captured
    HWND window = nullptr;
    RECT region{};               // Region: inside that monitor
    std::string label;           // "monitor 2", "window \"...\"", "the selected region"
};

struct TargetRequest {
    std::string target;   // "", "monitor", "window", "region"
    std::string monitor;  // "", "1".."n", "left", "right", "middle", "primary", "other"
    std::string window;   // part of a title or program name; empty = the active window
};

// "region" lets the user drag a rectangle (blocks; Esc, right click or `cancel` abandons). False with `error` set.
bool resolve_target(const TargetRequest& r, const std::atomic<bool>* cancel, Target& out, std::string& error);
// The part of one monitor a screen rectangle covers most of. False when it is off screen or too small.
bool region_target(const RECT& r, Target& out, std::string& error);

struct Shot {
    std::filesystem::path path;  // empty = failed
    int width = 0, height = 0;
    bool copied = false;
    std::string error;
};
Shot screenshot(const Target& t, bool copy_to_clipboard);

struct RecordOptions {
    int duration_s = 0;  // 0 = until stopped (at most kDefaultMaxSeconds)
    bool system_audio = true;
    bool microphone = false;
};
constexpr int kDefaultMaxSeconds = 30 * 60;  // safety limit when no duration was asked for
constexpr int kAbsoluteMaxSeconds = 2 * 60 * 60;

struct Started {
    int id = 0;  // 0 = failed
    std::filesystem::path path;
    std::string error, note;  // note: e.g. "without microphone (...)"
};
struct Finished {
    int id = 0;  // 0 = there was nothing to stop
    std::filesystem::path path;  // empty = nothing was saved
    double seconds = 0;
    std::string reason;  // why it ended, when not asked to; or what went wrong
};

Started start_recording(const Target& t, const RecordOptions& o);
// Blocks until the file is complete. id 0 = whatever is recording; another recording than `id` is left alone.
Finished stop_recording(int id = 0);
bool recording();
// Called (on the recorder thread) when a recording ends by itself: Stop button, time limit, window closed, error.
void set_notify(std::function<void(const Finished&)> fn);
void shutdown();  // finishes the current file; nothing else is notified afterwards

// The newest capture: "screenshot", "recording" or "any". Empty when there is none.
std::filesystem::path last_capture(const std::string& kind);
void set_output_dirs_for_tests(const std::filesystem::path& videos, const std::filesystem::path& pictures);
// <dir>/<stem>.<ext>, or "<stem> (2).<ext>"...: created empty here, so it can never replace an existing file.
std::filesystem::path reserve_file(const std::filesystem::path& dir, const std::wstring& stem, const std::wstring& ext);

// ---- windows of the recorder (capture_ui_win.cpp), each on its own thread
class Indicator {  // red dot, elapsed time and a Stop button, top centre of the monitor; never part of a capture
public:
    Indicator(HMONITOR monitor, std::function<void()> on_stop);
    ~Indicator();
    HWND hwnd() const;

private:
    struct Impl;
    Impl* impl_;
};
// Drag a rectangle over the dimmed desktop. False when abandoned.
bool select_region(const std::atomic<bool>* cancel, RECT& out);

}  // namespace vc::capture
