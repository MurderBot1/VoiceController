#pragma once
#include <windows.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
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

// One conversation with its own agent (own context). Several run concurrently; each has a card in the HUD.
struct Session {
    int id = 0;
    std::unique_ptr<agent::Agent> agent;
    agent::RunContext ctx;           // active window when the conversation started
    std::atomic<bool> busy{false};   // transcribing or waiting for the agent
    std::atomic<bool> cancel{false};
    int messages = 0;                // completed exchanges (UI thread)
    std::wstring last_transcript, last_answer;  // UI thread
};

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
    void handle_text(std::shared_ptr<Session> s, const std::string& text);  // worker thread
    void speak(const std::string& text, const std::shared_ptr<Session>& session);  // worker thread, blocking
    void show_menu();
    void open_settings(bool first_run);
    void capture_foreground();
    std::shared_ptr<Session> begin_session(bool* is_reply);
    void submit_text(const std::string& text);
    void session_card(int id, HudKind kind, const std::wstring& status, const std::wstring& transcript = L"", const std::wstring& detail = L"");
    void dismiss_session(int id);
    void select_session(int id);
    bool confirm_action(int session_id, const std::string& description);  // worker thread; blocks for the user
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
    std::thread init_thread_, update_thread_;
    std::atomic<bool> speech_ready_{false};
    std::atomic<bool> quitting_{false};
    std::string backend_text_;
    UINT taskbar_created_ = 0;
    ULONGLONG press_tick_ = 0;
    int press_button_ = 0;
    tools::Registry registry_;
    std::map<int, std::shared_ptr<Session>> sessions_;  // UI thread only
    int next_session_id_ = 0;
    int target_session_ = 0;       // conversation the current recording replies to (0 = new)
    std::atomic<int> workers_{0};  // running conversation threads
    std::mutex tts_mu_, confirm_mu_;
    std::atomic<int> speaking_session_{0};  // conversation whose answer is being spoken right now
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
