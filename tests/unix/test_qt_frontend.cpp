// Offscreen tests for QtFrontend: Frontend contract wiring, tray actions against a Config, post(), confirm() from a
// worker thread and the services().host hooks (with a fake service table, no core::Assistant needed).
#include <QAction>
#include <QApplication>
#include <QPushButton>
#include <QThread>
#include <QTimer>

#include <string>
#include <thread>

#include "core/services.h"
#include "qt/confirm_dialog.h"
#include "qt/qt_frontend.h"
#include "test.h"
#include "unix/test_qt_util.h"

using namespace vc::qt;

namespace {

// Restores the process-wide service table after a test overrides save_config / host callbacks.
struct ServicesGuard {
    vc::core::Services saved;
    ServicesGuard() : saved(vc::core::services()) {}
    ~ServicesGuard() { vc::core::services() = saved; }
};

}  // namespace

TEST(qt_frontend_cards_selection_and_status) {
    vc::Config cfg;
    QtFrontend fe(cfg);
    CHECK(fe.tray().is_visible());
    CHECK(fe.selected_card() == 0);

    vc::core::Card card;
    card.id = 4;
    card.kind = vc::core::CardKind::Done;
    card.status = "Done";
    card.transcript = "\"turn it down\"";
    card.detail = "Volume set to 30 percent.";
    card.messages = 2;
    fe.show_card(card);
    CHECK(fe.hud().has_card(4));
    CHECK(fe.hud().card_count() == 1);

    fe.set_selected_card(4);
    CHECK(fe.selected_card() == 4);
    CHECK(fe.hud().shows_selected_hint(4));
    fe.clear_selection();
    CHECK(fe.selected_card() == 0);

    fe.show_listening("Replying to turn it down");
    CHECK(fe.hud().has_card(HudOverlay::kListenId));
    fe.hide_listening();
    CHECK(!fe.hud().has_card(HudOverlay::kListenId));

    fe.toast(vc::core::CardKind::Error, "Oops", "Something failed", 3);
    CHECK(fe.hud().has_card(HudOverlay::kToastId));
    fe.remove_card(4);
    CHECK(!fe.hud().has_card(4));

    fe.speech_status(true, "Parakeet STT on CPU");
    CHECK(fe.tray().tooltip() == QStringLiteral("VoiceController - Parakeet STT on CPU"));
    CHECK(fe.tray().backend_text() == QStringLiteral("Parakeet STT on CPU"));
    fe.speech_status(false, "unavailable");
    CHECK(fe.tray().icon() == Tray::Icon::Error);
    CHECK(fe.tray().tooltip() == QStringLiteral("VoiceController - speech unavailable"));

    fe.set_recording(true);
    CHECK(fe.tray().icon() == Tray::Icon::Active);
    fe.set_recording(false);
    CHECK(fe.tray().icon() == Tray::Icon::Idle);
}

TEST(qt_frontend_tray_actions_update_config) {
    ServicesGuard guard;
    int saves = 0;
    vc::core::services().save_config = [&](const vc::Config&) {
        ++saves;
        return true;
    };

    vc::Config cfg;
    cfg.tts_enabled = true;
    cfg.failed_backends = {"cuda"};
    QtFrontend fe(cfg);

    fe.tray().pause_action()->trigger();
    CHECK(cfg.paused);
    CHECK(fe.tray().icon() == Tray::Icon::Paused);
    fe.tray().pause_action()->trigger();
    CHECK(!cfg.paused);
    CHECK(saves == 2);
    fe.tray().tts_action()->trigger();  // toggles Voice feedback off
    CHECK(!cfg.tts_enabled);
    CHECK(!fe.tray().tts_enabled());
    CHECK(saves == 3);

    fe.tray().repair_action()->trigger();  // forgets cached GPU failures
    CHECK(cfg.failed_backends.empty());
    CHECK(saves == 4);

    // Settings action opens A10's window (stub until it lands) without crashing.
    fe.tray().settings_action()->trigger();

    fe.apply_config();
    CHECK(fe.tray().tts_enabled() == cfg.tts_enabled);
}

TEST(qt_frontend_post_runs_on_ui_thread) {
    vc::Config cfg;
    QtFrontend fe(cfg);
    bool ran = false;
    QThread* ran_on = nullptr;
    fe.post([&] {
        ran = true;
        ran_on = QThread::currentThread();
    });
    CHECK(vctest_qt::wait_until([&] { return ran; }, 1000));
    CHECK(ran);
    CHECK(ran_on == QApplication::instance()->thread());
    fe.shutdown();
    fe.shutdown();  // idempotent
}

TEST(qt_frontend_confirm_from_worker_thread) {
    vc::Config cfg;
    QtFrontend fe(cfg);

    auto run_confirm = [&](bool click_allow) {
        bool result = !click_allow;
        QTimer clicker;
        clicker.setInterval(20);
        QObject::connect(&clicker, &QTimer::timeout, [&] {
            if (auto* d = qobject_cast<ConfirmDialog*>(QApplication::activeModalWidget())) {
                clicker.stop();
                (click_allow ? d->allow_button() : d->deny_button())->click();
            }
        });
        clicker.start();
        std::thread worker([&] { result = fe.confirm("Run the test command"); });
        const bool settled = vctest_qt::wait_until([&] { return result == click_allow; }, 4000);
        clicker.stop();
        if (worker.joinable()) worker.join();
        CHECK(settled);
        return result;
    };

    CHECK(run_confirm(true));
    CHECK(!run_confirm(false));

    // After shutdown no new confirmation dialogs are shown.
    fe.shutdown();
    CHECK(!fe.confirm("Too late"));
}

TEST(qt_frontend_install_services_host_hooks) {
    ServicesGuard guard;
    vc::Config cfg;
    QtFrontend fe(cfg);
    fe.install_services(true);
    auto& host = vc::core::services().host;
    CHECK(static_cast<bool>(host.relaunch));
    CHECK(static_cast<bool>(host.history_changed));
    CHECK(static_cast<bool>(host.hook_failed));
    CHECK(static_cast<bool>(host.setup_progress));
    CHECK(host.launched_for_update);

    int history = 0;
    QObject::connect(&fe, &QtFrontend::history_changed, [&] { ++history; });
    vc::core::services().host.history_changed();
    CHECK(vctest_qt::wait_until([&] { return history == 1; }, 1000));

    vc::core::services().host.hook_failed();
    CHECK(fe.tray().icon() == Tray::Icon::Error);
}
