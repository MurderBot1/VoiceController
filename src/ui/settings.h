#pragma once
#include <windows.h>

#include <functional>

#include "app/config.h"
#include "hw/gpu_detect.h"

namespace vc {

// Settings / first-run setup window: AI backend + API key + Test Connection, local model downloader,
// push-to-talk, HUD, speech backend and update options. UI thread only; a single instance at a time.
class SettingsWindow {
public:
    static void open(HINSTANCE inst, const Config& current, const HardwareInfo& hw, bool first_run,
                     std::function<void(const Config&)> on_save);
    static bool is_open();
};

}  // namespace vc
