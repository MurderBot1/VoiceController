#include "qt/settings_window.h"

#include <QButtonGroup>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <utility>

#include "core/assistant.h"
#include "qt/binding_capture.h"
#include "qt/pages/conversations_page.h"
#include "qt/pages/general_page.h"
#include "qt/pages/memory_page.h"
#include "qt/pages/page_style.h"
#include "qt/pages/skills_page.h"
#include "qt/pages/tools_page.h"
#include "qt/theme.h"
#include "util.h"
#include "version.h"

namespace vc::qt {
namespace {

SettingsContext g_ctx;
SettingsWindow* g_instance = nullptr;

std::string normalize_theme(const std::string& mode) {
    return (mode == "light" || mode == "dark") ? mode : "system";
}

}  // namespace

SettingsWindow::SettingsWindow(SettingsContext ctx, bool first_run, QWidget* parent)
    : QDialog(parent), ctx_(std::move(ctx)), first_run_(first_run) {
    setObjectName(QStringLiteral("settingsWindow"));
    setWindowTitle(first_run_ ? QStringLiteral("Welcome to VoiceController")
                              : QStringLiteral("VoiceController Settings"));
    resize(1170, 760);
    setModal(false);

    initial_cfg_ = ctx_.config ? *ctx_.config : Config{};
    orig_mode_ = normalize_theme(initial_cfg_.theme);
    theme_choice_ = orig_mode_;

    HardwareInfo hw = ctx_.hardware ? *ctx_.hardware : HardwareInfo{};
    platform::HotkeyListener* listener = ctx_.hotkeys_override;
    if (!listener && ctx_.assistant) listener = &ctx_.assistant->hotkeys();

    // ---- sidebar
    auto* sidebar = new QFrame(this);
    sidebar->setObjectName(QStringLiteral("sidebar"));
    sidebar->setFixedWidth(190);
    auto* side = new QVBoxLayout(sidebar);
    side->setContentsMargins(16, 18, 16, 16);
    side->setSpacing(4);

    auto* brand_row = new QHBoxLayout();
    brand_row->setContentsMargins(0, 0, 0, 0);
    brand_row->setSpacing(8);
    auto* dot = new QLabel(QStringLiteral("\u25cf"), sidebar);
    dot->setObjectName(QStringLiteral("brandDot"));
    brand_row->addWidget(dot);
    auto* brand_col = new QVBoxLayout();
    brand_col->setContentsMargins(0, 0, 0, 0);
    brand_col->setSpacing(0);
    auto* brand = new QLabel(QStringLiteral("VoiceController"), sidebar);
    brand->setObjectName(QStringLiteral("brand"));
    brand_col->addWidget(brand);
    auto* version = new QLabel(QStringLiteral("v") + QString::fromLatin1(VC_VERSION_STRING), sidebar);
    version->setObjectName(QStringLiteral("version"));
    brand_col->addWidget(version);
    brand_row->addLayout(brand_col, 1);
    side->addLayout(brand_row);
    side->addSpacing(18);

    auto* nav_group = new QButtonGroup(this);
    nav_group->setExclusive(true);
    const char* nav_names[5] = {"Settings", "Skills", "Conversations", "Memory", "Tools"};
    const char* nav_objects[5] = {"navSettings", "navSkills", "navConversations", "navMemory", "navTools"};
    for (int i : {0, 1, 4, 2, 3}) {  // Tools sits under Skills, as on Windows; page numbers stay put
        auto* b = new QPushButton(QString::fromLatin1(nav_names[i]), sidebar);
        b->setObjectName(QStringLiteral("nav"));
        b->setProperty("navId", i);
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setMinimumHeight(42);
        b->setAccessibleName(QString::fromLatin1(nav_objects[i]));
        nav_group->addButton(b, i);
        nav_[i] = b;
        side->addWidget(b);
        connect(b, &QPushButton::clicked, this, [this, i] { set_page(i); });
    }
    side->addStretch(1);

    auto* theme_label = new QLabel(QStringLiteral("Theme"), sidebar);
    theme_label->setObjectName(QStringLiteral("fieldLabel"));
    side->addWidget(theme_label);
    auto* theme_row = new QHBoxLayout();
    theme_row->setContentsMargins(0, 0, 0, 0);
    theme_row->setSpacing(4);
    auto* theme_group = new QButtonGroup(this);
    theme_group->setExclusive(true);
    const char* theme_names[3] = {"Auto", "Light", "Dark"};
    const char* theme_modes[3] = {"system", "light", "dark"};
    for (int i = 0; i < 3; ++i) {
        auto* b = new QPushButton(QString::fromLatin1(theme_names[i]), sidebar);
        b->setObjectName(QStringLiteral("segment"));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setMinimumHeight(28);
        b->setToolTip(QStringLiteral("Theme: ") + QString::fromLatin1(theme_modes[i]));
        theme_group->addButton(b, i);
        theme_btns_[i] = b;
        theme_row->addWidget(b);
        const std::string mode = theme_modes[i];
        connect(b, &QPushButton::clicked, this, [this, mode] { preview_theme(mode); });
    }
    side->addLayout(theme_row);

    // ---- content
    auto* content_wrap = new QWidget(this);
    auto* content = new QVBoxLayout(content_wrap);
    content->setContentsMargins(28, 22, 28, 22);
    content->setSpacing(6);
    title_ = new QLabel(content_wrap);
    title_->setObjectName(QStringLiteral("pageTitle"));
    content->addWidget(title_);
    subtitle_ = new QLabel(content_wrap);
    subtitle_->setObjectName(QStringLiteral("pageSubtitle"));
    subtitle_->setWordWrap(true);
    content->addWidget(subtitle_);
    content->addSpacing(10);

    stack_ = new QStackedWidget(content_wrap);
    stack_->setObjectName(QStringLiteral("settingsStack"));
    general_ = new GeneralPage(initial_cfg_, hw, listener, stack_);
    skills_ = new SkillsPage(stack_);
    conversations_ = new ConversationsPage(stack_);
    stack_->addWidget(general_);
    stack_->addWidget(skills_);
    stack_->addWidget(conversations_);
    memory_ = new MemoryPage(stack_);
    stack_->addWidget(memory_);
    tools_ = new ToolsPage(ctx_.reload_tools, stack_);
    stack_->addWidget(tools_);
    content->addWidget(stack_, 1);

    auto* footer = new QHBoxLayout();
    footer->setContentsMargins(0, 8, 0, 0);
    footer->setSpacing(10);
    hint_ = new QLabel(content_wrap);
    hint_->setObjectName(QStringLiteral("hint"));
    hint_->setWordWrap(true);
    footer->addWidget(hint_, 1);
    cancel_btn_ = new QPushButton(QStringLiteral("Cancel"), content_wrap);
    cancel_btn_->setObjectName(QStringLiteral("secondary"));
    cancel_btn_->setMinimumWidth(100);
    footer->addWidget(cancel_btn_);
    save_btn_ = new QPushButton(first_run_ ? QStringLiteral("Finish setup") : QStringLiteral("Save"), content_wrap);
    save_btn_->setObjectName(QStringLiteral("primary"));
    save_btn_->setMinimumWidth(140);
    footer->addWidget(save_btn_);
    content->addLayout(footer);

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->addWidget(sidebar);
    root->addWidget(content_wrap, 1);

    connect(cancel_btn_, &QPushButton::clicked, this, &SettingsWindow::reject);
    connect(save_btn_, &QPushButton::clicked, this, &SettingsWindow::accept);

    set_theme_checked(theme_choice_);
    apply_theme();
    set_page(0);
}

SettingsWindow::~SettingsWindow() {
    if (general_) general_->binding_capture()->cancel_capture(), general_->dictation_capture()->cancel_capture();
    if (g_instance == this) g_instance = nullptr;
}

void SettingsWindow::set_context(SettingsContext ctx) { g_ctx = std::move(ctx); }

void SettingsWindow::show(bool first_run) {
    if (g_instance) {
        if (g_instance->isMinimized()) g_instance->showNormal();
        g_instance->raise();
        g_instance->activateWindow();
        return;
    }
    if (!g_ctx.config) {
        log("settings: show() called before SettingsWindow::set_context()");
        return;
    }
    auto* w = new SettingsWindow(g_ctx, first_run);
    w->setAttribute(Qt::WA_DeleteOnClose, true);
    g_instance = w;
    w->show();
    w->raise();
    w->activateWindow();
}

void SettingsWindow::close_if_open() {
    if (g_instance) g_instance->close();
}

bool SettingsWindow::is_open() { return g_instance != nullptr; }

void SettingsWindow::notify_history_changed() {
    if (g_instance && g_instance->conversations_) g_instance->conversations_->reload();
}

void SettingsWindow::set_theme_checked(const std::string& mode) {
    const std::string m = normalize_theme(mode);
    for (int i = 0; i < 3; ++i) {
        const char* modes[3] = {"system", "light", "dark"};
        theme_btns_[i]->setChecked(m == modes[i]);
    }
}

void SettingsWindow::apply_theme() {
    style::apply(this);
    if (general_) general_->apply_theme();
    if (skills_) skills_->apply_theme();
    if (conversations_) conversations_->apply_theme();
}

void SettingsWindow::preview_theme(const std::string& mode) {
    theme_choice_ = normalize_theme(mode);
    qt::set_mode(theme_choice_);
    set_theme_checked(theme_choice_);
    apply_theme();
}

void SettingsWindow::set_page(int page) {
    if (page < 0 || page > 4) page = 0;
    page_ = page;
    stack_->setCurrentIndex(page);
    for (int i = 0; i < 5; ++i) nav_[i]->setChecked(i == page);

    if (page == 0) {
        title_->setText(first_run_ ? QStringLiteral("Welcome to VoiceController") : QStringLiteral("Settings"));
        subtitle_->setText(first_run_ ? QStringLiteral("Let's get you set up. You can change all of this later from the tray icon.")
                                      : QStringLiteral("Choose your AI, voice and controls."));
        hint_->setText(first_run_ ? QStringLiteral("Your choices are saved when you finish setup.")
                                  : QStringLiteral("Changes are applied when you click Save."));
    } else if (page == 1) {
        title_->setText(QStringLiteral("Skills"));
        subtitle_->setText(
            QStringLiteral("Teach the assistant reusable behaviours. Enabled skills are applied to every request."));
        hint_->setText(QStringLiteral("Skills are saved with the Save skill button."));
        skills_->reload();
    } else if (page == 4) {
        title_->setText(QStringLiteral("Tools"));
        subtitle_->setText(QStringLiteral(
            "Everything the assistant can do: built-in tools, your plugin tools and the tools of your MCP servers."));
        hint_->setText(QStringLiteral("This list is read-only. Plugin tools can be deleted here."));
        tools_->reload();
    } else if (page == 3) {
        title_->setText(QStringLiteral("Memory"));
        subtitle_->setText(QStringLiteral("What the assistant remembers about you, and your routines."));
        hint_->setText(QStringLiteral("Stored only on this computer. Passwords and keys are never saved."));
        memory_->reload();
    } else {
        title_->setText(QStringLiteral("Conversations"));
        subtitle_->setText(QStringLiteral("Your recent voice commands and what the assistant did with them."));
        hint_->setText(QStringLiteral("Stored only on this computer. The last 200 conversations are kept."));
        conversations_->reload();
    }
}

void SettingsWindow::accept() {
    if (general_) general_->binding_capture()->cancel_capture(), general_->dictation_capture()->cancel_capture();
    if (!ctx_.config) {
        QDialog::reject();
        return;
    }
    Config c = *ctx_.config;
    general_->apply_to(c);
    c.theme = theme_choice_;
    c.setup_completed = true;
    if (!c.save()) log("settings: could not write config.json");
    *ctx_.config = c;
    if (ctx_.set_autostart) ctx_.set_autostart(c.autostart);
    if (ctx_.assistant) ctx_.assistant->apply_config();
    orig_mode_ = theme_choice_;
    if (ctx_.on_saved) ctx_.on_saved();
    QDialog::accept();
}

void SettingsWindow::reject() {
    if (general_) general_->binding_capture()->cancel_capture(), general_->dictation_capture()->cancel_capture();
    if (theme_choice_ != orig_mode_) {
        theme_choice_ = orig_mode_;
        qt::set_mode(theme_choice_);
        set_theme_checked(theme_choice_);
        apply_theme();
    }
    QDialog::reject();
}

}  // namespace vc::qt
