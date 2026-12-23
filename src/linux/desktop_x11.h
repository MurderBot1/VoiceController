#pragma once
// X11 (and XWayland) windows, monitors, synthetic input (XTest) and input observation (XInput2), spoken directly to
// the X server with Xlib. No wmctrl / xdotool / xprop. Without the X11 headers everything reports "unavailable".
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "posix/desktop.h"

namespace vc::desk::x11 {

bool available();  // an X display can be opened

std::vector<Window> windows(std::string* err);  // front to back
std::uint64_t active();                         // _NET_ACTIVE_WINDOW, 0 = none
bool activate(std::uint64_t id, std::string* err);
bool minimize(std::uint64_t id, std::string* err);
bool maximize(std::uint64_t id, bool on, std::string* err);
bool close(std::uint64_t id, std::string* err);
bool place(std::uint64_t id, const Box& frame, std::string* err);
std::vector<Monitor> monitors();
bool owns_point(int pid, int x, int y);

bool click(int x, int y, MouseButton b, int count, std::string* err);
bool drag(int x0, int y0, int x1, int y1, const StillOk& still_ok, std::string* err);
std::string key(const tools::uniximpl::Hotkey& h);
std::string type(const std::string& utf8, const StillOk& still_ok);
std::string scroll(const tools::uniximpl::ScrollSpec& s);

std::function<void()> observe(std::function<void(const InputEvent&)> sink, std::string* err);

// A panel's reserved edge (_NET_WM_STRUT_PARTIAL), in root window coordinates.
struct Strut {
    int left = 0, right = 0, top = 0, bottom = 0;
    int left_y0 = 0, left_y1 = 0, right_y0 = 0, right_y1 = 0;
    int top_x0 = 0, top_x1 = 0, bottom_x0 = 0, bottom_x1 = 0;
};
// The part of monitor `bounds` not covered by panels. `screen_w`/`screen_h` is the whole X screen.
Box work_area(const Box& bounds, int screen_w, int screen_h, const std::vector<Strut>& struts);

}  // namespace vc::desk::x11
