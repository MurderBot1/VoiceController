#pragma once
// Qt implementation of core::Frontend (and SelectionHost) for macOS/Linux: owns the HUD overlay and the tray icon,
// wires the tray menu to Config / core::Assistant / the updater (mirroring src/app/app.cpp App), and handles the
// worker-thread callbacks (confirm marshalled to the UI thread, post() queued onto the GUI thread).
#include <QObject>
#include <QString>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "app/config.h"
#include "core/frontend.h"
#include "core/frontend_ext.h"
#include "hw/backend_select.h"
#include "hw/gpu_detect.h"
#include "qt/hud_overlay.h"
#include "qt/tray.h"

class QTimer;

namespace vc::core {
class Assistant;
}

namespace vc::qt {

class ConfirmDialog;
class SetupDialog;

class QtFrontend : public QObject, public core::Frontend, public core::SelectionHost {
    Q_OBJECT
public:
    explicit QtFrontend(Config& cfg, QObject* parent = nullptr);
    ~QtFrontend() override;

    // Installs services().host callbacks (relaunch, history_changed, hook_failed, setup_progress, launched_for_update).
    // Call before constructing core::Assistant: Assistant snapshots the service table in its constructor.
    void install_services(bool launched_for_update);
    // Assistant outlives the frontend only if attached; set right after construction.
    void attach_assistant(core::Assistant* assistant) { assistant_ = assistant; }
    core::Assistant* assistant() const { return assistant_; }

    HudOverlay& hud() { return *hud_; }
    Tray& tray() { return tray_; }

    // Re-read theme-independent display settings after the Settings window saved a new Config.
    void apply_config();
    // The Settings window saved: apply, say so, and restart when the speech engine choice changed.
    void settings_saved(bool backend_changed);
    const HardwareInfo& hardware() const { return hardware_; }
    // Cancel dialogs/workers and stop accepting confirmations (called just before Assistant::shutdown()).
    void shutdown();
    // Quit the application event loop (tray Quit, setup cancelled, update restart).
    void quit();

    // ---- core::Frontend
    void show_card(const core::Card& card) override;
    void remove_card(int id) override;
    void show_listening(const std::string& reply_hint) override;
    void show_dictating() override;
    void hide_listening() override;
    void toast(core::CardKind kind, const std::string& title, const std::string& detail, double seconds) override;
    int selected_card() const override;
    void clear_selection() override;
    void speech_status(bool ready, const std::string& backend_text) override;
    void open_settings(bool first_run) override;
    void set_recording(bool recording) override;
    bool confirm(const std::string& description) override;
    void post(std::function<void()> fn) override;

    // ---- core::SelectionHost
    void set_selected_card(int id) override;

signals:
    // Emitted on the UI thread when a command finished (A10's Conversations page refreshes on it).
    void history_changed();
    void quit_requested();

private:
    void on_settings();
    void on_voice_feedback_toggled(bool on);
    void on_pause_toggled(bool on);
    void show_tray_state();  // icon and tooltip: paused or ready
    void on_repair();
    void on_open_data();
    void on_open_logs();
    void show_setup(const std::vector<Backend>& chain, std::function<void(bool, std::vector<Backend>)> done);
    void check_for_updates(bool manual, bool install_now);
    void try_apply_pending_update();
    void relaunch();
    void save_config();
    static bool is_dev_build();

    Config& cfg_;
    HardwareInfo hardware_;
    core::Assistant* assistant_ = nullptr;
    std::unique_ptr<HudOverlay> hud_;
    Tray tray_;
    SetupDialog* setup_ = nullptr;
    ConfirmDialog* active_confirm_ = nullptr;

    QTimer* update_first_ = nullptr;
    QTimer* update_periodic_ = nullptr;
    QTimer* apply_timer_ = nullptr;
    std::thread update_thread_;
    std::atomic<bool> update_busy_{false};
    std::atomic<bool> quitting_{false};
    bool shutting_down_ = false;

    // Pending update state (UI thread only).
    bool pending_available_ = false;
    std::string pending_version_;
    std::string pending_tag_;
    std::filesystem::path staged_;
    QString backend_text_;
};

}  // namespace vc::qt
