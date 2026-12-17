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
#include "update/updater.h"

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
    void begin_startup();
    void init_speech_async();
    void run_benchmarks_if_needed(const std::vector<Backend>& chain);
    void relaunch(const wchar_t* flag = L"--restarted");
    void set_status(HudKind kind, const std::wstring& status, const std::wstring& transcript = L"",
                    const std::wstring& detail = L"", double autohide = 0);
    // updates
    void check_for_updates(bool manual, bool install_now = false);
    void try_apply_pending_update();
    bool idle() const;

    HINSTANCE inst_ = nullptr;
    HWND hwnd_ = nullptr;
    Config cfg_;
    HardwareInfo hw_;
    Overlay overlay_;
    Tray tray_;
    Recorder recorder_;
    Player player_;
    SpeechEngine speech_;
    std::thread init_thread_, worker_, update_thread_;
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
    // update state (UI thread unless noted)
    std::atomic<bool> update_busy_{false};
    updater::UpdateInfo pending_;               // available release (notify mode) 
    std::filesystem::path staged_;              // verified download waiting for an idle moment
    bool post_update_ = false;
};

constexpr UINT WM_VC_PTT = WM_APP + 2;   // wParam 1/0 down/up, lParam button
constexpr UINT WM_VC_TRAY = WM_APP + 3;

}  // namespace vc
