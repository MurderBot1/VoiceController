#pragma once
#include <windows.h>

#include <string>

namespace vc {

// Global push-to-talk via the mouse side buttons (WH_MOUSE_LL on a dedicated thread).
// Posts `msg` to `target` with wParam = 1 (pressed) / 0 (released), lParam = 1 (XButton1) / 2 (XButton2).
namespace mouse_hook {

bool start(HWND target, UINT msg);
void stop();
// button: "xbutton1" | "xbutton2" | "both"
void configure(const std::string& button, bool suppress);
// Re-sends a side-button click that we swallowed (used for short taps so Back/Forward still works).
void replay_click(int xbutton);

}  // namespace mouse_hook
}  // namespace vc
