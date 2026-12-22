#pragma once
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include "app/config.h"
#include "hw/gpu_detect.h"
#include "platform/hotkey.h"

namespace vc {

// Warning lines shown under the push-to-talk binding control, in order: plain left/right click, an unmodified
// letter/digit/space key while "Block default action" is on, duplicate bindings, Escape as a binding, and a dictation
// binding that clashes with push-to-talk.
std::vector<std::string> binding_warning_lines(const std::vector<platform::Binding>& bindings, bool suppress_default,
                                               const std::vector<platform::Binding>& dictation = {});

// Settings / first-run setup window (custom-drawn, light/dark themed). Pages:
//  - General: AI backend + API key + Test Connection, local model downloader, binding control, speech engine, updates
//  - Skills: list/create/edit/delete the skills the assistant follows
// UI thread only; a single instance at a time.
class SettingsWindow {
public:
    // `hotkeys` is Assistant::hotkeys(), used for binding capture (null: a private listener is created on demand).
    static void open(HINSTANCE inst, const Config& current, const HardwareInfo& hw, bool first_run,
                     std::function<void(const Config&)> on_save, platform::HotkeyListener* hotkeys = nullptr);
    static bool is_open();
    static HWND handle();  // for IsDialogMessage (Tab / Esc handling) in the main loop; null if closed
    static void notify_history_changed();  // a command finished: refresh the Conversations page if it is showing
    // The app registers this so Reload / Delete in the Tools view also refresh the running assistant's tool registry.
    static void set_tools_changed_handler(std::function<void()> fn);
};

}  // namespace vc
