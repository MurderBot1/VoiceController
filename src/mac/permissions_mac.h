#pragma once
// macOS privacy permissions needed for a global push-to-talk tap:
//   - Accessibility (AXIsProcessTrusted): lets a default (active) CGEventTap swallow events and lets replay post input.
//   - Input Monitoring (CGPreflightListenEventAccess): lets the process observe global keyboard/mouse events.
// The formatting helper is inline so tests can verify the wording without touching the real permission state.
#include <string>

namespace vc::platform::mac {

struct PermissionStatus {
    bool accessibility = false;
    bool input_monitoring = false;
    bool ok() const { return accessibility && input_monitoring; }
};

// Empty when both are granted; otherwise instructions for System Settings with the app name and restart step.
inline std::string permission_problem_text(bool accessibility, bool input_monitoring) {
    if (accessibility && input_monitoring) return {};
    if (!accessibility && !input_monitoring) {
        return "Global push-to-talk is blocked by macOS permissions. Open System Settings > Privacy & Security > "
               "Accessibility: enable VoiceController, then restart the app. Also open System Settings > Privacy & "
               "Security > Input Monitoring: enable VoiceController, then restart the app.";
    }
    if (!accessibility) {
        return "Accessibility permission is required for global push-to-talk. Open System Settings > Privacy & "
               "Security > Accessibility: enable VoiceController, then restart the app.";
    }
    return "Input Monitoring permission is required for global push-to-talk. Open System Settings > Privacy & "
           "Security > Input Monitoring: enable VoiceController, then restart the app.";
}

// Current permission state (safe to call from any thread; never prompts).
PermissionStatus check_permissions();

// Shows the system prompts when possible and opens the relevant System Settings pane for whichever permission is
// missing. Returns the resulting status (normally still missing until the user toggles it and restarts).
PermissionStatus request_permissions();

// Opens System Settings > Privacy & Security > Accessibility (or Input Monitoring when accessibility is granted).
void open_permission_settings(bool accessibility, bool input_monitoring);

}  // namespace vc::platform::mac
