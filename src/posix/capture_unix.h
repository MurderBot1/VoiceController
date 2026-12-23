#pragma once
// screenshot / screen_record / stop_recording / open_last_capture and read_screen / look_at_screen on macOS and Linux:
// the same tools, arguments and tiers as on Windows (tools/capture_tools.cpp, tools/screen.cpp). The OS parts are
// behind posix/capture_backend.h.
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "posix/capture_backend.h"
#include "tools/capture_host.h"

namespace vc::capture::posix {

// Windows of the app itself (the Qt front end installs them, see qt/capture_ui.cpp). Called from worker threads; they
// must not wait for the UI thread except select_region.
struct UiHooks {
    // Shows "REC 0:05 [Stop]" near the top of the monitor; returns what closes it again.
    std::function<std::function<void()>(const Rect& monitor, const Rect& captured, std::function<void()> on_stop)> indicator;
    // Lets the user drag a rectangle (desktop coordinates). False when abandoned.
    std::function<bool(const std::atomic<bool>* cancel, Rect& out)> select_region;
    std::function<bool(const std::vector<unsigned char>& png)> copy_png;
};
void set_ui_hooks(UiHooks hooks);

struct TargetRequest {
    std::string target;   // "", "monitor", "window", "region"
    std::string monitor;  // "", "1".."n", "left", "right", "middle", "primary", "other"
    std::string window;   // part of a title or program name; empty = the active window
};

// Index into `all` (already sorted left to right) of the monitor `name` means; -1 = there is none. `current`: the one
// with the active window.
int pick_monitor(const std::vector<Monitor>& all, const std::string& name, int current);
void sort_monitors(std::vector<Monitor>& all);
// The part of one monitor a rectangle covers most of. False when it is off screen or too small.
bool region_target(const std::vector<Monitor>& all, const Rect& r, Target& out, std::string& error);
// <dir>/<stem>.<ext>, or "<stem> (2).<ext>"...: created empty here, so it can never replace an existing file.
std::filesystem::path reserve_file(const std::filesystem::path& dir, const std::string& stem, const std::string& ext);
// The newest capture: "screenshot", "recording" or "any". Empty when there is none.
std::filesystem::path last_capture(const std::string& kind);
void set_output_dirs_for_tests(const std::filesystem::path& videos, const std::filesystem::path& pictures);

}  // namespace vc::capture::posix

namespace vc::tools::capture {
Host unix_host();
}  // namespace vc::tools::capture
