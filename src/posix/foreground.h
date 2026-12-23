#pragma once
// The window the user is working in (the macOS/Linux side of GetForegroundWindow). Used for the agent's "active window"
// context, dictation's focus check and the "HUD on the active window's monitor" setting.
#include <cstdint>
#include <string>

namespace vc::platform {

struct Foreground {
    std::uint64_t window = 0;  // 0 = unknown (no permission, native Wayland window, no display)
    std::string title;         // may be empty (macOS without Accessibility permission)
    std::string process;       // program name
    int x = 0, y = 0, width = 0, height = 0;  // screen coordinates; width 0 = unknown
};

Foreground foreground_window();

}  // namespace vc::platform
