#pragma once
// System tray icon + menu for the macOS/Linux Qt app, mirroring the Windows tray (src/app/app.cpp App::show_menu).
// Icons are drawn with QPainter (same microphone glyph as src/ui/tray.cpp) so no resource files are needed; on macOS
// they are template (mask) images tinted by the menu bar. The Tray only emits intent signals; QtFrontend wires them
// to Config / assistant / updater actions.
#include <QIcon>
#include <QObject>
#include <QString>

class QAction;
class QMenu;
class QSystemTrayIcon;

namespace vc::qt {

class Tray : public QObject {
    Q_OBJECT
public:
    enum class Icon { Idle, Active, Error, Paused };

    explicit Tray(QObject* parent = nullptr);
    ~Tray() override;

    void show();
    void hide();
    bool is_visible() const { return visible_; }

    void set_icon(Icon i);
    Icon icon() const { return icon_; }
    const QIcon& icon_image() const { return icons_[static_cast<int>(icon_)]; }
    void set_tooltip(const QString& t);
    QString tooltip() const { return tooltip_; }

    void set_backend_text(const QString& text);
    QString backend_text() const { return backend_text_; }
    void set_version(const QString& version);
    void set_tts_enabled(bool on);
    void set_paused(bool on);  // checks "Pause listening" without emitting
    bool tts_enabled() const;
    void set_available_update(const QString& version);  // empty = no pending update
    QString available_update() const { return available_update_; }

    QMenu* menu() const { return menu_; }
    QAction* settings_action() const { return settings_action_; }
    QAction* pause_action() const { return pause_action_; }
    QAction* tts_action() const { return tts_action_; }
    QAction* check_updates_action() const { return check_updates_action_; }
    QAction* install_update_action() const { return install_update_action_; }
    QAction* repair_action() const { return repair_action_; }
    QAction* open_data_action() const { return open_data_action_; }
    QAction* open_logs_action() const { return open_logs_action_; }
    QAction* quit_action() const { return quit_action_; }

signals:
    void settings_requested();
    void pause_toggled(bool on);
    void voice_feedback_toggled(bool on);
    void check_updates_requested();
    void install_update_requested();
    void repair_requested();
    void open_data_requested();
    void open_logs_requested();
    void quit_requested();

private:
    static QIcon make_icon(Icon i, bool template_image);

    QSystemTrayIcon* tray_ = nullptr;
    QMenu* menu_ = nullptr;
    QAction* title_action_ = nullptr;
    QAction* backend_action_ = nullptr;
    QAction* install_update_action_ = nullptr;
    QAction* settings_action_ = nullptr;
    QAction* pause_action_ = nullptr;
    QAction* tts_action_ = nullptr;
    QAction* check_updates_action_ = nullptr;
    QAction* repair_action_ = nullptr;
    QAction* open_data_action_ = nullptr;
    QAction* open_logs_action_ = nullptr;
    QAction* quit_action_ = nullptr;
    QIcon icons_[4];
    Icon icon_ = Icon::Idle;
    bool visible_ = false;
    QString tooltip_ = QStringLiteral("VoiceController");
    QString backend_text_;
    QString available_update_;
};

}  // namespace vc::qt
