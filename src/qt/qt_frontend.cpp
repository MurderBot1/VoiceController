#include "qt/qt_frontend.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QMetaObject>
#include <QProcess>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <utility>

#include "core/assistant.h"
#include "core/services.h"
#include "qt/confirm_dialog.h"
#include "qt/settings_window.h"
#include "qt/setup_dialog.h"
#include "util.h"
#include "version.h"

#ifdef VC_HAVE_UNIX_UPDATER
#include "update/updater.h"
#endif

namespace vc::qt {
namespace {

struct ConfirmState {
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    bool answer = false;

    void finish(bool a) {
        {
            std::lock_guard<std::mutex> lk(mu);
            done = true;
            answer = a;
        }
        cv.notify_all();
    }
};

QString path_to_qstring(const std::filesystem::path& p) { return QString::fromUtf8(p.string().c_str()); }

}  // namespace

QtFrontend::QtFrontend(Config& cfg, QObject* parent) : QObject(parent), cfg_(cfg), hud_(std::make_unique<HudOverlay>()) {
    tray_.set_version(QString::fromLatin1(VC_VERSION_STRING));
    tray_.set_tts_enabled(cfg_.tts_enabled);
    tray_.set_paused(cfg_.paused);
    show_tray_state();

    hud_->configure(cfg_.corner, cfg_.opacity, cfg_.hud_monitor);
    hud_->set_level_source([this] { return assistant_ ? assistant_->mic_level() : 0.0f; });
    hud_->set_handlers(
        [this](int id) {
            if (assistant_) assistant_->dismiss(id);
            else hud_->remove_card(id);
        },
        [this](int id) {
            if (assistant_) assistant_->select(id);
        });

    connect(&tray_, &Tray::settings_requested, this, [this] { on_settings(); });
    connect(&tray_, &Tray::pause_toggled, this, [this](bool on) { on_pause_toggled(on); });
    connect(&tray_, &Tray::voice_feedback_toggled, this, [this](bool on) { on_voice_feedback_toggled(on); });
    connect(&tray_, &Tray::check_updates_requested, this, [this] { check_for_updates(true, false); });
    connect(&tray_, &Tray::install_update_requested, this, [this] {
        if (pending_available_) check_for_updates(true, true);
    });
    connect(&tray_, &Tray::repair_requested, this, [this] { on_repair(); });
    connect(&tray_, &Tray::open_data_requested, this, [this] { on_open_data(); });
    connect(&tray_, &Tray::open_logs_requested, this, [this] { on_open_logs(); });
    connect(&tray_, &Tray::quit_requested, this, [this] { quit(); });
    tray_.show();

    update_first_ = new QTimer(this);
    update_first_->setSingleShot(true);
    connect(update_first_, &QTimer::timeout, this, [this] { check_for_updates(false, false); });

    update_periodic_ = new QTimer(this);
    update_periodic_->setInterval(6 * 60 * 60 * 1000);
    connect(update_periodic_, &QTimer::timeout, this, [this] { check_for_updates(false, false); });

    apply_timer_ = new QTimer(this);
    apply_timer_->setSingleShot(true);
    connect(apply_timer_, &QTimer::timeout, this, [this] { try_apply_pending_update(); });

#ifdef VC_HAVE_UNIX_UPDATER
    if (!is_dev_build() && cfg_.update_mode != "off") {
        update_first_->start(20 * 1000);
        update_periodic_->start();
    }
#endif
}

QtFrontend::~QtFrontend() {
    quitting_.store(true);
    shutting_down_ = true;
    if (active_confirm_) active_confirm_->reject();
    if (setup_) {
        setup_->abort();
        delete setup_;
        setup_ = nullptr;
    }
    if (update_thread_.joinable()) update_thread_.join();
}

bool QtFrontend::is_dev_build() { return std::string(VC_VERSION_STRING) == "0.0.0"; }

void QtFrontend::install_services(bool launched_for_update) {
    core::services().detect_hardware = [this, detect = core::services().detect_hardware] {
        hardware_ = detect ? detect() : HardwareInfo{};  // Settings shows the GPU and which local models fit
        return hardware_;
    };
    auto& host = core::services().host;
    host.relaunch = [this] { relaunch(); };
    host.history_changed = [this] {
        post([this] {
            emit history_changed();
            SettingsWindow::notify_history_changed();
        });
    };
    host.hook_failed = [this] { tray_.set_icon(Tray::Icon::Error); };
    host.launched_for_update = launched_for_update;
    host.setup_progress = [this](const std::vector<Backend>& chain, std::function<void(bool, std::vector<Backend>)> done) {
        show_setup(chain, std::move(done));
    };
}

void QtFrontend::apply_config() {
    hud_->configure(cfg_.corner, cfg_.opacity, cfg_.hud_monitor);
    hud_->refresh_theme();
    tray_.set_tts_enabled(cfg_.tts_enabled);
    tray_.set_paused(cfg_.paused);
}

void QtFrontend::shutdown() {
    if (shutting_down_) return;
    shutting_down_ = true;
    quitting_.store(true);
    if (active_confirm_) active_confirm_->reject();
    if (setup_) {
        setup_->abort();
        setup_->deleteLater();
        setup_ = nullptr;
    }
}

void QtFrontend::settings_saved(bool backend_changed) {
    apply_config();
    toast(core::CardKind::Info, backend_changed ? "Restarting to apply the speech engine change..." : "Settings saved", "", 2);
    if (backend_changed) relaunch();
}

void QtFrontend::quit() {
    if (quitting_.exchange(true)) return;
    emit quit_requested();
    QCoreApplication::quit();
}

void QtFrontend::save_config() {
    if (auto& svc = core::services(); svc.save_config) {
        svc.save_config(cfg_);
    } else {
        cfg_.save();
    }
}

// ---------------------------------------------------------------------------------------------------- core::Frontend

void QtFrontend::show_card(const core::Card& card) {
    hud_->show_card(card.id, card.kind, card.status, card.transcript, card.detail,
                    card.sticky ? 0 : HudOverlay::kHourMs, card.messages);
}

void QtFrontend::remove_card(int id) { hud_->remove_card(id); }

void QtFrontend::show_listening(const std::string& reply_hint) {
    hud_->show_notice(HudOverlay::kListenId, core::CardKind::Listening, "Listening...", "", reply_hint, 0);
}

void QtFrontend::hide_listening() { hud_->remove_card(HudOverlay::kListenId); }

void QtFrontend::show_dictating() {
    hud_->show_notice(HudOverlay::kListenId, core::CardKind::Dictating, "Dictating...", "", "Release to type at the cursor", 0);
}

void QtFrontend::toast(core::CardKind kind, const std::string& title, const std::string& detail, double seconds) {
    hud_->show_notice(HudOverlay::kToastId, kind, title, "", detail, seconds);
}

int QtFrontend::selected_card() const { return hud_->selected(); }

void QtFrontend::clear_selection() { hud_->set_selected(0); }

void QtFrontend::set_selected_card(int id) { hud_->set_selected(id); }

void QtFrontend::speech_status(bool ready, const std::string& backend_text) {
    if (ready) {
        backend_text_ = QString::fromStdString(backend_text);
        tray_.set_backend_text(backend_text_);
        show_tray_state();
    } else if (backend_text == "unavailable") {
        tray_.set_icon(Tray::Icon::Error);
        tray_.set_tooltip(QStringLiteral("VoiceController - speech unavailable"));
    }
}

void QtFrontend::open_settings(bool first_run) { SettingsWindow::show(first_run); }

void QtFrontend::set_recording(bool recording) {
    tray_.set_icon(recording ? Tray::Icon::Active : cfg_.paused ? Tray::Icon::Paused : Tray::Icon::Idle);
}

bool QtFrontend::confirm(const std::string& description) {
    if (quitting_.load()) return false;
    if (QThread::currentThread() == thread()) return show_confirm_dialog(description);

    auto state = std::make_shared<ConfirmState>();
    const QString desc = QString::fromStdString(description);
    const bool posted = QMetaObject::invokeMethod(
        this,
        [this, state, desc] {
            if (quitting_.load()) {
                state->finish(false);
                return;
            }
            ConfirmDialog dlg(desc.toStdString());
            active_confirm_ = &dlg;
            const int rc = dlg.exec();
            active_confirm_ = nullptr;
            state->finish(rc == QDialog::Accepted);
        },
        Qt::QueuedConnection);
    if (!posted) return false;

    std::unique_lock<std::mutex> lk(state->mu);
    while (!state->done) {
        if (quitting_.load()) return false;
        state->cv.wait_for(lk, std::chrono::milliseconds(100));
    }
    return state->answer;
}

void QtFrontend::post(std::function<void()> fn) {
    if (!fn) return;
    QMetaObject::invokeMethod(this, [fn = std::move(fn)] { fn(); }, Qt::QueuedConnection);
}

// ---------------------------------------------------------------------------------------------------- tray actions

void QtFrontend::on_settings() { open_settings(false); }

void QtFrontend::on_pause_toggled(bool on) {
    cfg_.paused = on;
    save_config();
    if (assistant_) assistant_->apply_config();
    show_tray_state();
    toast(core::CardKind::Info, on ? "Paused" : "Listening again", "", 2);
}

void QtFrontend::show_tray_state() {
    tray_.set_icon(cfg_.paused ? Tray::Icon::Paused : Tray::Icon::Idle);
    const QString state = cfg_.paused ? QStringLiteral("paused") : backend_text_;
    tray_.set_tooltip(state.isEmpty() ? QStringLiteral("VoiceController") : QStringLiteral("VoiceController - ") + state);
}

void QtFrontend::on_voice_feedback_toggled(bool on) {
    cfg_.tts_enabled = on;
    save_config();
    if (!on && assistant_) assistant_->apply_config();
}

void QtFrontend::on_repair() {
    cfg_.failed_backends.clear();
    save_config();
    if (assistant_) assistant_->start();
}

void QtFrontend::on_open_data() {
    QDesktopServices::openUrl(QUrl::fromLocalFile(path_to_qstring(app_dir())));
}

void QtFrontend::on_open_logs() {
    QDesktopServices::openUrl(QUrl::fromLocalFile(path_to_qstring(app_dir() / "logs")));
}

void QtFrontend::relaunch() {
    QString exe = QCoreApplication::applicationFilePath();
#ifdef Q_OS_LINUX
    // Inside an AppImage the running file disappears with its mount; start the AppImage itself.
    if (const QString image = qEnvironmentVariable("APPIMAGE"); !image.isEmpty()) exe = image;
#endif
    if (!QProcess::startDetached(exe, QStringList{QStringLiteral("--restarted")}))
        log("relaunch failed: %s", exe.toLocal8Bit().constData());
    quit();
}

// ---------------------------------------------------------------------------------------------------- setup dialog

void QtFrontend::show_setup(const std::vector<Backend>& chain, std::function<void(bool, std::vector<Backend>)> done) {
    if (setup_) {
        setup_->abort();
        setup_->deleteLater();
        setup_ = nullptr;
    }
    auto* dlg = new SetupDialog(chain);
    setup_ = dlg;
    dlg->set_done_callback([this, dlg, done](bool ok, std::vector<Backend> unavailable) {
        if (setup_ == dlg) setup_ = nullptr;
        dlg->deleteLater();
        if (!ok) {  // setup quit: shut down (Windows destroys the main window)
            quit();
            return;
        }
        if (done) done(true, std::move(unavailable));
    });
    dlg->show();
    dlg->start();
}

// ---------------------------------------------------------------------------------------------------- updates

void QtFrontend::check_for_updates(bool manual, bool install_now) {
#ifdef VC_HAVE_UNIX_UPDATER
    if (update_busy_.exchange(true)) return;
    if (is_dev_build()) {
        update_busy_.store(false);
        if (manual) toast(core::CardKind::Info, "Development build", "Auto-update is disabled for local builds.", 4);
        return;
    }
    if (manual) toast(core::CardKind::Info, "Checking for updates...", "", 0);
    if (update_thread_.joinable()) update_thread_.join();
    const bool beta = cfg_.update_channel == "beta";
    const bool auto_mode = cfg_.update_mode == "auto";
    update_thread_ = std::thread([this, manual, install_now, beta, auto_mode] {
        updater::UpdateInfo info;
        std::string err;
        if (!updater::check_latest(VC_VERSION_STRING, beta, &info, &err)) {
            log("update check failed: %s", err.c_str());
            post([this, manual, err] {
                update_busy_.store(false);
                if (manual) toast(core::CardKind::Error, "Update check failed", err, 5);
            });
            return;
        }
        if (!info.available) {
            post([this, manual] {
                update_busy_.store(false);
                pending_available_ = false;
                pending_version_.clear();
                pending_tag_.clear();
                tray_.set_available_update(QString());
                if (manual)
                    toast(core::CardKind::Done, "You're up to date", "VoiceController v" + std::string(VC_VERSION_STRING),
                          3);
            });
            return;
        }
        log("update available: %s (current %s)", info.tag.c_str(), VC_VERSION_STRING);
        if (!(install_now || auto_mode)) {
            post([this, info] {
                update_busy_.store(false);
                pending_available_ = true;
                pending_version_ = info.version;
                pending_tag_ = info.tag;
                tray_.set_available_update(QString::fromStdString(info.version));
                toast(core::CardKind::Info, "Update available: v" + info.version,
                      "Open the tray menu to install it.", 6);
            });
            return;
        }
        std::filesystem::path staged;
        const bool dl = updater::download_verified(info, nullptr, &quitting_, &staged, &err);
        post([this, info, dl, staged, err] {
            update_busy_.store(false);
            if (!dl) {
                log("update download failed: %s", err.c_str());
                toast(core::CardKind::Error, "Update failed", err, 6);
                return;
            }
            pending_available_ = true;
            pending_version_ = info.version;
            pending_tag_ = info.tag;
            tray_.set_available_update(QString::fromStdString(info.version));
            staged_ = staged;
            try_apply_pending_update();
        });
    });
#else
    (void)install_now;
    if (manual) {
        if (is_dev_build())
            toast(core::CardKind::Info, "Development build", "Auto-update is disabled for local builds.", 4);
        else
            toast(core::CardKind::Info, "Update check unavailable", "This build does not include the updater.", 5);
    }
#endif
}

void QtFrontend::try_apply_pending_update() {
#ifdef VC_HAVE_UNIX_UPDATER
    if (staged_.empty()) {
        apply_timer_->stop();
        return;
    }
    if (!(assistant_ && assistant_->idle() && !SettingsWindow::is_open())) {  // busy: retry in a minute
        apply_timer_->start(60 * 1000);
        return;
    }
    apply_timer_->stop();
    std::string err;
    if (!updater::apply_staged(staged_, &err)) {
        log("applying update failed: %s", err.c_str());
        toast(core::CardKind::Error, "Update could not be installed", err, 6);
        std::error_code ec;
        std::filesystem::remove(staged_, ec);
        staged_.clear();
        return;
    }
    log("update to %s installed; restarting", pending_tag_.c_str());
    toast(core::CardKind::Info, "Updating to v" + pending_version_ + "...", "Restarting", 3);
    staged_.clear();
    if (!updater::restart_after_update(&err)) {
        log("restarting after update failed: %s", err.c_str());
        toast(core::CardKind::Error, "Update could not be restarted", err, 6);
        return;
    }
    quit();
#endif
}

}  // namespace vc::qt
