#pragma once
// Qt Settings window (A10) with full parity to the Windows window (src/ui/settings.cpp): sidebar with
// Settings / Skills / Conversations, System/Light/Dark theme switch, push-to-talk rebinding, Save/Cancel semantics
// (theme preview reverts on Cancel).
//
// Static API expected by A09 (qt-shell):
//   vc::qt::SettingsWindow::show(first_run) / close_if_open()
// Before the first show(), the Qt host wires the window once with SettingsWindow::set_context(...) (same Config object
// that core::Assistant holds, the assistant, the detected hardware, optional autostart/toast hooks) and calls
// SettingsWindow::notify_history_changed() from Host::history_changed (UI thread).
#include <QDialog>

#include <functional>
#include <string>

#include "app/config.h"
#include "hw/gpu_detect.h"

class QLabel;
class QPushButton;
class QStackedWidget;

namespace vc::core { class Assistant; }
namespace vc::platform { class HotkeyListener; }

namespace vc::qt {

class GeneralPage;
class SkillsPage;
class ConversationsPage;
class MemoryPage;
class ToolsPage;

struct SettingsContext {
    Config* config = nullptr;             // live Config owned by the front end and shared with Assistant
    core::Assistant* assistant = nullptr; // used for Assistant::hotkeys() and Assistant::apply_config()
    const HardwareInfo* hardware = nullptr;
    platform::HotkeyListener* hotkeys_override = nullptr;  // tests: use this listener instead of Assistant::hotkeys()
    std::function<void(bool)> set_autostart;               // A14 autostart hook (optional)
    std::function<void()> on_saved;                        // host hook after Save + apply_config (toast etc.)
    std::function<void()> reload_tools;                    // re-read plugin manifests and mcp.json
};

class SettingsWindow : public QDialog {
    Q_OBJECT
public:
    using QDialog::show;  // keep QWidget::show() visible alongside the static show(bool first_run)

    explicit SettingsWindow(SettingsContext ctx, bool first_run, QWidget* parent = nullptr);
    ~SettingsWindow() override;

    static void set_context(SettingsContext ctx);
    static void show(bool first_run);
    static void close_if_open();
    static bool is_open();
    static void notify_history_changed();  // a command finished: refresh the Conversations page

    // Exposed for tests and host integration.
    int current_page() const { return page_; }
    void set_page(int page);
    void preview_theme(const std::string& mode);
    void apply_theme();
    GeneralPage* general_page() const { return general_; }
    SkillsPage* skills_page() const { return skills_; }
    ConversationsPage* conversations_page() const { return conversations_; }
    QPushButton* save_button() const { return save_btn_; }
    QPushButton* cancel_button() const { return cancel_btn_; }

public slots:
    void accept() override;  // Save / Finish setup
    void reject() override;  // Cancel: reverts a previewed theme

private:
    void set_theme_checked(const std::string& mode);

    SettingsContext ctx_;
    Config initial_cfg_;
    bool first_run_ = false;
    std::string orig_mode_ = "system";
    std::string theme_choice_ = "system";
    int page_ = 0;

    QStackedWidget* stack_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* subtitle_ = nullptr;
    QLabel* hint_ = nullptr;
    QPushButton* save_btn_ = nullptr;
    QPushButton* cancel_btn_ = nullptr;
    QPushButton* nav_[5] = {};
    QPushButton* theme_btns_[3] = {nullptr, nullptr, nullptr};
    GeneralPage* general_ = nullptr;
    SkillsPage* skills_ = nullptr;
    ConversationsPage* conversations_ = nullptr;
    MemoryPage* memory_ = nullptr;
    ToolsPage* tools_ = nullptr;
};

}  // namespace vc::qt
