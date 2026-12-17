#pragma once
#include <windows.h>

#include <atomic>
#include <memory>
#include <string>
#include <thread>

#include "agent/runner.h"
#include "app/config.h"
#include "audio/player.h"
#include "audio/recorder.h"
#include "hw/gpu_detect.h"
#include "speech/speech_engine.h"
#include "tools/registry.h"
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
    void process_clip(std::vector<float> samples);
    void handle_text(const std::string& text);  // worker thread
    void speak(const std::string& text);        // worker thread, blocking
    void show_menu();
    void open_settings(bool first_run);
    void capture_foreground();
    bool confirm_action(const std::string& description);  // worker thread; blocks for the user
    void apply_config();
    void init_speech_async();
    void relaunch();
    void set_status(HudKind kind, const std::wstring& status, const std::wstring& transcript = L"",
                    const std::wstring& detail = L"", double autohide = 0);

    HINSTANCE inst_ = nullptr;
    HWND hwnd_ = nullptr;
    Config cfg_;
    HardwareInfo hw_;
    Overlay overlay_;
    Tray tray_;
    Recorder recorder_;
    Player player_;
    SpeechEngine speech_;
    std::thread init_thread_, worker_;
    std::atomic<bool> speech_ready_{false};
    std::atomic<bool> quitting_{false};
    std::string backend_text_;
    UINT taskbar_created_ = 0;
    ULONGLONG press_tick_ = 0;
    int press_button_ = 0;
    std::atomic<bool> busy_{false};
    std::atomic<bool> cancel_{false};
    tools::Registry registry_;
    std::unique_ptr<agent::Agent> agent_;
    agent::RunContext fg_;
};

constexpr UINT WM_VC_PTT = WM_APP + 2;   // wParam 1/0 down/up, lParam button
constexpr UINT WM_VC_TRAY = WM_APP + 3;

}  // namespace vc
