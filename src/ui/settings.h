#pragma once
#include <windows.h>

#include <functional>

#include "app/config.h"
#include "hw/gpu_detect.h"

namespace vc {

// Settings / first-run setup window (custom-drawn, light/dark themed). Two pages:
//  - General: AI backend + API key + Test Connection, local model downloader, controls, speech engine, updates
//  - Skills: list/create/edit/delete the skills the assistant follows
// UI thread only; a single instance at a time.
class SettingsWindow {
public:
    static void open(HINSTANCE inst, const Config& current, const HardwareInfo& hw, bool first_run,
                     std::function<void(const Config&)> on_save);
    static bool is_open();
    static HWND handle();  // for IsDialogMessage (Tab / Esc handling) in the main loop; null if closed
    static void notify_history_changed();  // a command finished: refresh the Conversations page if it is showing
};

}  // namespace vc
