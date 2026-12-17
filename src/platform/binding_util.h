#pragma once
// Helpers for Binding that the hotkey contract (hotkey.h) intentionally does not declare.
#include <string>

#include "platform/hotkey.h"

namespace vc::platform {

// True for plain left (1) / right (2) mouse buttons: usable, but they fire on every click.
bool is_risky_mouse(int mouse_button);

// User-facing warning for a risky binding (plain left/right click); empty when there is nothing to warn about.
std::string binding_warning(const Binding& b);

}  // namespace vc::platform
