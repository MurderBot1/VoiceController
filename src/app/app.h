#pragma once
#include <windows.h>

#include <atomic>
#include <memory>
#include <string>
#include <thread>

#include "app/config.h"
#include "audio/recorder.h"
#include "ui/overlay.h"
#include "ui/tray.h"

namespace vc {

class App {
public:
    App();
    ~App();
    int run(HINSTANCE inst);

private:
    static LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT, WPARAM, LPARAM);
    void on_ptt(bool down, int button);
    void on_release_short(int button);
    void process_clip(std::vector<float> samples);
    void show_menu();
    void apply_config();

    HINSTANCE inst_ = nullptr;
    HWND hwnd_ = nullptr;
    Config cfg_;
    Overlay overlay_;
    Tray tray_;
    Recorder recorder_;
    UINT taskbar_created_ = 0;
    ULONGLONG press_tick_ = 0;
    int press_button_ = 0;
    std::atomic<bool> busy_{false};
};

constexpr UINT WM_VC_PTT = WM_APP + 2;   // wParam 1/0 down/up, lParam button
constexpr UINT WM_VC_TRAY = WM_APP + 3;

}  // namespace vc
