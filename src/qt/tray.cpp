#include "qt/tray.h"

#include <QAction>
#include <QCursor>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QSignalBlocker>
#include <QSystemTrayIcon>

namespace vc::qt {
namespace {

bool use_template_icon() {
#if defined(Q_OS_MACOS)
    return true;  // menu-bar template image (the OS tints it for light/dark menu bars)
#else
    return false;
#endif
}

}  // namespace

QIcon Tray::make_icon(Icon i, bool template_image) {
    const int S = 64;
    QPixmap pm(S, S);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    QColor fg;
    if (template_image) {
        fg = QColor(0, 0, 0);  // mask: only the alpha channel matters
    } else {
        const QColor disc = i == Icon::Active  ? QColor(0xEF, 0x4D, 0x54)
                            : i == Icon::Error ? QColor(0xF5, 0xA6, 0x23)
                            : i == Icon::Paused ? QColor(0x80, 0x80, 0x80)
                                               : QColor(0x40, 0x80, 0xFF);
        p.setPen(Qt::NoPen);
        p.setBrush(disc);
        p.drawEllipse(QPointF(S / 2.0, S / 2.0), S / 2.0 - 1.0, S / 2.0 - 1.0);
        fg = QColor(255, 255, 255);
    }

    // Microphone glyph: capsule body, U-shaped cradle, stem and base (same shape as the Windows tray icon).
    QPainterPath body;
    body.addRoundedRect(QRectF(24, 10, 16, 28), 8, 8);
    p.setPen(Qt::NoPen);
    p.setBrush(fg);
    p.drawPath(body);
    QPen pen(fg, 4.0, Qt::SolidLine, Qt::RoundCap);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawArc(QRectF(16, 16, 32, 30), 180 * 16, 180 * 16);
    p.drawLine(QPointF(32, 47), QPointF(32, 53));
    p.drawLine(QPointF(23, 53), QPointF(41, 53));
    p.end();

    QIcon icon(pm);
    if (template_image) icon.setIsMask(true);
    return icon;
}

Tray::Tray(QObject* parent) : QObject(parent) {
    const bool tmpl = use_template_icon();
    for (int i = 0; i < 4; ++i) icons_[i] = make_icon(static_cast<Icon>(i), tmpl);

    menu_ = new QMenu();
    title_action_ = menu_->addAction(QStringLiteral("VoiceController"));
    title_action_->setEnabled(false);
    backend_action_ = menu_->addAction(QString());
    backend_action_->setEnabled(false);
    backend_action_->setVisible(false);
    menu_->addSeparator();

    install_update_action_ = menu_->addAction(QString());
    install_update_action_->setObjectName(QStringLiteral("installUpdateAction"));
    install_update_action_->setVisible(false);
    connect(install_update_action_, &QAction::triggered, this, &Tray::install_update_requested);

    pause_action_ = menu_->addAction(QStringLiteral("Pause listening"));
    pause_action_->setObjectName(QStringLiteral("pauseAction"));
    pause_action_->setCheckable(true);
    connect(pause_action_, &QAction::toggled, this, &Tray::pause_toggled);

    settings_action_ = menu_->addAction(QStringLiteral("Settings..."));
    settings_action_->setObjectName(QStringLiteral("settingsAction"));
    connect(settings_action_, &QAction::triggered, this, &Tray::settings_requested);

    tts_action_ = menu_->addAction(QStringLiteral("Voice feedback"));
    tts_action_->setObjectName(QStringLiteral("voiceFeedbackAction"));
    tts_action_->setCheckable(true);
    tts_action_->setChecked(true);
    connect(tts_action_, &QAction::toggled, this, &Tray::voice_feedback_toggled);

    check_updates_action_ = menu_->addAction(QStringLiteral("Check for updates"));
    check_updates_action_->setObjectName(QStringLiteral("checkUpdatesAction"));
    connect(check_updates_action_, &QAction::triggered, this, &Tray::check_updates_requested);

    repair_action_ = menu_->addAction(QStringLiteral("Repair downloads"));
    repair_action_->setObjectName(QStringLiteral("repairAction"));
    connect(repair_action_, &QAction::triggered, this, &Tray::repair_requested);

    open_data_action_ = menu_->addAction(QStringLiteral("Open data folder"));
    open_data_action_->setObjectName(QStringLiteral("openDataAction"));
    connect(open_data_action_, &QAction::triggered, this, &Tray::open_data_requested);

    open_logs_action_ = menu_->addAction(QStringLiteral("Open logs folder"));
    open_logs_action_->setObjectName(QStringLiteral("openLogsAction"));
    connect(open_logs_action_, &QAction::triggered, this, &Tray::open_logs_requested);

    menu_->addSeparator();
    quit_action_ = menu_->addAction(QStringLiteral("Quit"));
    quit_action_->setObjectName(QStringLiteral("quitAction"));
    connect(quit_action_, &QAction::triggered, this, &Tray::quit_requested);

    tray_ = new QSystemTrayIcon(icons_[static_cast<int>(icon_)], this);
    tray_->setContextMenu(menu_);
    tray_->setToolTip(tooltip_);
    connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
#if !defined(Q_OS_MACOS)
        // macOS opens the context menu on click by itself; on Linux/Windows a left click should open the menu too.
        if (reason == QSystemTrayIcon::Trigger && menu_ && tray_) menu_->popup(QCursor::pos());
#else
        (void)reason;
#endif
    });
}

Tray::~Tray() {
    if (tray_) {
        tray_->hide();
        tray_->setContextMenu(nullptr);
    }
    delete menu_;
    menu_ = nullptr;
}

void Tray::show() {
    if (tray_) tray_->show();
    visible_ = true;
}

void Tray::hide() {
    if (tray_) tray_->hide();
    visible_ = false;
}

void Tray::set_icon(Icon i) {
    if (i == icon_ && tray_ && tray_->icon().cacheKey() == icons_[static_cast<int>(i)].cacheKey()) return;
    icon_ = i;
    if (tray_) tray_->setIcon(icons_[static_cast<int>(icon_)]);
}

void Tray::set_tooltip(const QString& t) {
    if (t == tooltip_) return;
    tooltip_ = t;
    if (tray_) tray_->setToolTip(tooltip_);
}

void Tray::set_backend_text(const QString& text) {
    backend_text_ = text;
    if (!backend_action_) return;
    backend_action_->setText(text);
    backend_action_->setVisible(!text.isEmpty());
}

void Tray::set_version(const QString& version) {
    if (title_action_) title_action_->setText(QStringLiteral("VoiceController v") + version);
}

void Tray::set_tts_enabled(bool on) {
    if (!tts_action_) return;
    const QSignalBlocker block(tts_action_);
    tts_action_->setChecked(on);
}

void Tray::set_paused(bool on) {
    if (!pause_action_) return;
    const QSignalBlocker block(pause_action_);
    pause_action_->setChecked(on);
}

bool Tray::tts_enabled() const { return tts_action_ && tts_action_->isChecked(); }

void Tray::set_available_update(const QString& version) {
    available_update_ = version;
    if (!install_update_action_) return;
    if (version.isEmpty()) {
        install_update_action_->setVisible(false);
        install_update_action_->setText(QString());
    } else {
        install_update_action_->setText(QStringLiteral("Install update v%1 and restart").arg(version));
        install_update_action_->setVisible(true);
    }
}

}  // namespace vc::qt
