#pragma once
#include <windows.h>

#include <string>

namespace vc {
// Compact always-on-top Allow/Deny prompt for confirm-tier tool calls. Runs a nested message loop on the
// UI thread. Deny is the default button; Esc or a 30 s timeout also denies.
bool show_confirm_dialog(HINSTANCE inst, const std::wstring& what);
}  // namespace vc
