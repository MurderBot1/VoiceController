// Offscreen tests for the tray icon + menu (actions emit intent signals, state helpers update the menu).
#include <QAction>
#include <QIcon>
#include <QMenu>

#include "qt/tray.h"
#include "test.h"

using namespace vc::qt;

TEST(tray_menu_actions_and_signals) {
    Tray tray;
    tray.set_version(QStringLiteral("1.2.3"));
    CHECK(tray.menu() != nullptr);

    bool has_title = false, has_backend = false;
    for (QAction* a : tray.menu()->actions()) {
        if (a->text() == QStringLiteral("VoiceController v1.2.3")) has_title = true;
        if (a->text() == QStringLiteral("Parakeet STT on CPU")) has_backend = true;
    }
    CHECK(has_title);
    CHECK(!has_backend);  // hidden until speech_status(true, ...)

    int settings = 0, checks = 0, repairs = 0, installs = 0, opens_data = 0, opens_logs = 0, quits = 0;
    int feedback = -1;
    QObject::connect(&tray, &Tray::settings_requested, [&] { ++settings; });
    QObject::connect(&tray, &Tray::check_updates_requested, [&] { ++checks; });
    QObject::connect(&tray, &Tray::repair_requested, [&] { ++repairs; });
    QObject::connect(&tray, &Tray::install_update_requested, [&] { ++installs; });
    QObject::connect(&tray, &Tray::open_data_requested, [&] { ++opens_data; });
    QObject::connect(&tray, &Tray::open_logs_requested, [&] { ++opens_logs; });
    QObject::connect(&tray, &Tray::quit_requested, [&] { ++quits; });
    QObject::connect(&tray, &Tray::voice_feedback_toggled, [&](bool on) { feedback = on ? 1 : 0; });

    tray.settings_action()->trigger();
    CHECK(settings == 1);

    CHECK(tray.tts_enabled());
    tray.tts_action()->trigger();
    CHECK(feedback == 0);
    CHECK(!tray.tts_enabled());
    // Programmatic update must not re-emit the toggled signal.
    tray.set_tts_enabled(true);
    CHECK(tray.tts_enabled());
    CHECK(feedback == 0);

    tray.check_updates_action()->trigger();
    CHECK(checks == 1);
    tray.repair_action()->trigger();
    CHECK(repairs == 1);
    tray.open_data_action()->trigger();
    tray.open_logs_action()->trigger();
    CHECK(opens_data == 1);
    CHECK(opens_logs == 1);
    tray.quit_action()->trigger();
    CHECK(quits == 1);

    // "Install update v..." action only appears while an update is pending.
    CHECK(!tray.install_update_action()->isVisible());
    tray.set_available_update(QStringLiteral("0.2.0"));
    CHECK(tray.install_update_action()->isVisible());
    CHECK(tray.install_update_action()->text() == QStringLiteral("Install update v0.2.0 and restart"));
    CHECK(tray.available_update() == QStringLiteral("0.2.0"));
    tray.install_update_action()->trigger();
    CHECK(installs == 1);
    tray.set_available_update(QString());
    CHECK(!tray.install_update_action()->isVisible());
}

TEST(tray_icons_tooltip_and_visibility) {
    Tray tray;
    CHECK(!tray.is_visible());
    tray.show();
    CHECK(tray.is_visible());
    tray.hide();
    CHECK(!tray.is_visible());

    tray.set_tooltip(QStringLiteral("VoiceController - Parakeet STT on CPU"));
    CHECK(tray.tooltip() == QStringLiteral("VoiceController - Parakeet STT on CPU"));

    tray.set_backend_text(QStringLiteral("Parakeet STT on CPU"));
    CHECK(tray.backend_text() == QStringLiteral("Parakeet STT on CPU"));

    tray.set_icon(Tray::Icon::Active);
    CHECK(tray.icon() == Tray::Icon::Active);
    const qint64 active_key = tray.icon_image().cacheKey();
    tray.set_icon(Tray::Icon::Idle);
    CHECK(tray.icon() == Tray::Icon::Idle);
    CHECK(tray.icon_image().cacheKey() != active_key);
    tray.set_icon(Tray::Icon::Error);
    CHECK(tray.icon() == Tray::Icon::Error);
    CHECK(!tray.icon_image().isNull());
}
