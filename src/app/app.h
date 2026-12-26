#pragma once
#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include "app/config.h"
#include "core/assistant.h"
#include "core/frontend.h"
#include "core/frontend_ext.h"
#include "hw/gpu_detect.h"
#include "ui/overlay.h"
#include "ui/tray.h"
#include "update/updater.h"

namespace vc {

// Windows front end: Win32 window/tray/overlay/settings/update glue around the portable core::Assistant.
class App : public core::Frontend, public core::SelectionHost {
public:
    App();
    ~App();
    int run(HINSTANCE inst);

private:
    static LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT, WPARAM, LPARAM);
    void show_menu();
    void show_tray_state();  // icon and tooltip: paused or ready
    void apply_config();
    void install_services();
    void relaunch(const wchar_t* flag = L"--restarted");
    void check_for_updates(bool manual, bool install_now = false);
    void try_apply_pending_update();
    bool idle() const;

    // core::Frontend + SelectionHost
    void show_card(const core::Card& card) override;
    void remove_card(int id) override;
    void show_listening(const std::string& reply_hint) override;
    void show_dictating() override;
    void hide_listening() override;
    void toast(core::CardKind kind, const std::string& title, const std::string& detail, double seconds) override;
    int selected_card() const override;
    void clear_selection() override;
    void set_selected_card(int id) override;
    void speech_status(bool ready, const std::string& backend_text) override;
    void open_settings(bool first_run) override;
    void set_recording(bool recording) override;
    bool confirm(const std::string& description) override;
    void post(std::function<void()> fn) override;

    HINSTANCE inst_ = nullptr;
    HWND hwnd_ = nullptr;
    Config cfg_;
    HardwareInfo hw_;
    std::string backend_text_;
    std::unique_ptr<core::Assistant> assistant_;
    Overlay overlay_;
    Tray tray_;
    std::thread update_thread_;
    std::atomic<bool> quitting_{false};
    bool post_update_ = false;
    UINT taskbar_created_ = 0;
    std::atomic<bool> update_busy_{false};
    updater::UpdateInfo pending_;
    std::filesystem::path staged_;
};

constexpr UINT WM_VC_TRAY = WM_APP + 3;

}  // namespace vc
