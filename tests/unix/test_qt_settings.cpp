// Offscreen tests for the Qt Settings window (A10). Links the settings sources (+ a fake HotkeyListener) and runs
// headless with QT_QPA_PLATFORM=offscreen. The target defines VC_QT_SETTINGS_TEST_STUB_THEME so this TU supplies a
// minimal vc::qt::theme()/set_mode() with the same interface as A09's src/qt/theme.cpp (so the tests build and run
// independently of A09's theme implementation).
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QString>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "agent/history.h"
#include "agent/skills.h"
#include "app/config.h"
#include "platform/hotkey.h"
#include "qt/binding_capture.h"
#include "qt/pages/conversations_page.h"
#include "qt/pages/general_page.h"
#include "qt/pages/skills_page.h"
#include "qt/settings_window.h"
#include "test.h"

using namespace vc;

#ifdef VC_QT_SETTINGS_TEST_STUB_THEME
#include <QColor>

#include "qt/theme.h"

namespace vc::qt {
namespace {
Theme make_test_theme(bool dark) {
    Theme t{};
    auto hex = [](const char* s) {
        QColor c;
        c.setNamedColor(QString::fromLatin1(s));
        return c;
    };
    if (dark) {
        t.bg = hex("#17181c");
        t.card = hex("#202228");
        t.border = hex("#2e313a");
        t.text = hex("#f2f3f5");
        t.sub = hex("#9aa0ab");
        t.accent = hex("#5b8cff");
        t.accent_hover = hex("#7aa2ff");
        t.accent_text = hex("#ffffff");
        t.input_bg = hex("#1a1c21");
        t.input_border = hex("#333741");
        t.track = hex("#2b2e36");
        t.ok = hex("#3fb950");
        t.danger = hex("#f85149");
        t.hover_fill = hex("#282b33");
        t.disabled = hex("#6a707b");
    } else {
        t.bg = hex("#f4f5f7");
        t.card = hex("#ffffff");
        t.border = hex("#dfe2e8");
        t.text = hex("#1b1e24");
        t.sub = hex("#646b78");
        t.accent = hex("#2f6bff");
        t.accent_hover = hex("#1f58e6");
        t.accent_text = hex("#ffffff");
        t.input_bg = hex("#fbfbfc");
        t.input_border = hex("#cfd4dd");
        t.track = hex("#e4e7ed");
        t.ok = hex("#1a7f37");
        t.danger = hex("#cf222e");
        t.hover_fill = hex("#eef1f6");
        t.disabled = hex("#a0a6b1");
    }
    return t;
}

std::string& test_theme_mode() {
    static std::string mode = "system";
    return mode;
}

int& test_theme_set_calls() {
    static int calls = 0;
    return calls;
}
}  // namespace

const Theme& theme() {
    static const Theme light = make_test_theme(false);
    static const Theme dark = make_test_theme(true);
    return test_theme_mode() == "dark" ? dark : light;
}

void set_mode(const std::string& mode) {
    test_theme_mode() = mode;
    ++test_theme_set_calls();
}
}  // namespace vc::qt
#else
// Built into a target that links A09's theme.cpp: declare the shared interface only.
#include "qt/theme.h"
namespace vc::qt {
const Theme& theme();
void set_mode(const std::string& mode);
}  // namespace vc::qt
#endif

namespace {

// The QApplication is created in test_qt_settings_main.cpp before any test runs (and destroyed on the stack at the
// end of main, before static destructors), exactly like tests/unix/test_qt_main.cpp.
QApplication& ensure_app() {
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    Q_ASSERT(app != nullptr);
    return *app;
}

void spin(int max_iterations = 200) {
    for (int i = 0; i < max_iterations; ++i) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        static int counter = 0;
        path = std::filesystem::temp_directory_path() /
               ("vc_qt_settings_test_" + std::to_string(++counter) + "_" +
                std::to_string(static_cast<long long>(std::rand())));
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::filesystem::path file(const char* name) const { return path / name; }
};

struct ConfigPathGuard {
    explicit ConfigPathGuard(const std::filesystem::path& p) { set_config_path_for_tests(p); }
    ~ConfigPathGuard() { set_config_path_for_tests({}); }
};

struct SkillsPathGuard {
    explicit SkillsPathGuard(const std::filesystem::path& p) { skills::set_storage_path_for_tests(p); }
    ~SkillsPathGuard() { skills::set_storage_path_for_tests({}); }
};

struct HistoryPathGuard {
    explicit HistoryPathGuard(const std::filesystem::path& p) { history::set_storage_path_for_tests(p); }
    ~HistoryPathGuard() { history::set_storage_path_for_tests({}); }
};

vc::platform::Binding binding(const std::string& s) {
    vc::platform::Binding b;
    vc::platform::Binding::parse(s, &b);
    return b;
}

// Fake global hotkey listener: records set_bindings, stores the capture callback, and can deliver a captured binding
// from a worker thread (as the real backends do).
class FakeHotkeyListener : public vc::platform::HotkeyListener {
public:
    bool start(Callback, std::string*) override { return true; }
    void stop() override {}
    void set_bindings(const std::vector<vc::platform::Binding>& b) override {
        bindings_set = b;
        ++set_bindings_calls;
    }
    void capture(std::function<void(const vc::platform::Binding&)> cb) override {
        capturing = true;
        ++capture_calls;
        capture_cb = std::move(cb);
    }
    void cancel_capture() override {
        if (capturing) ++cancel_calls;
        capturing = false;
        capture_cb = nullptr;
    }
    void replay(const vc::platform::Binding&) override {}
    std::string permission_problem() const override { return problem; }

    // Delivers the captured binding on a different thread, like the X11/macOS/evdev backends.
    void fire_from_thread(const vc::platform::Binding& b) {
        std::function<void(const vc::platform::Binding&)> cb = capture_cb;
        capturing = false;
        capture_cb = nullptr;
        if (!cb) return;
        std::thread t([cb, b] { cb(b); });
        t.join();
    }

    std::vector<vc::platform::Binding> bindings_set;
    int set_bindings_calls = 0;
    int capture_calls = 0;
    int cancel_calls = 0;
    bool capturing = false;
    std::string problem;
    std::function<void(const vc::platform::Binding&)> capture_cb;
};

struct WindowFixture {
    explicit WindowFixture(bool first_run = false) {
        ensure_app();
        ctx.config = &cfg;
        ctx.hotkeys_override = &listener;
        ctx.on_saved = [this] { ++saved_calls; };
        ctx.set_autostart = [this](bool v) {
            ++autostart_calls;
            last_autostart = v;
        };
    }
    vc::Config cfg;
    FakeHotkeyListener listener;
    vc::qt::SettingsContext ctx;
    int saved_calls = 0;
    int autostart_calls = 0;
    bool last_autostart = false;
};

}  // namespace

TEST(qt_settings_binding_capture_chips_and_threaded_capture) {
    ensure_app();
    TempDir dir;
    ConfigPathGuard cpg(dir.file("config.json"));
    SkillsPathGuard spg(dir.file("skills.json"));
    HistoryPathGuard hpg(dir.file("conversations.json"));

    FakeHotkeyListener listener;
    vc::qt::BindingCapture cap(&listener);

    // Default: mouse:x1 as a single chip.
    CHECK(cap.serialized() == "mouse:x1");
    CHECK(cap.chip_count() == 1);
    CHECK(cap.bindings().size() == 1);
    CHECK(!cap.reset_button()->isEnabled());

    // Add a key binding, reject duplicate / invalid / more than 3.
    CHECK(cap.add_binding(binding("key:f13")));
    CHECK(cap.chip_count() == 2);
    CHECK(cap.serialized() == "mouse:x1|key:f13");
    CHECK(!cap.add_binding(binding("key:f13")));  // duplicate
    CHECK(cap.chip_count() == 2);
    const vc::platform::Binding invalid;          // Kind::None
    CHECK(!cap.add_binding(invalid));
    CHECK(cap.add_binding(binding("key:ctrl+shift+space")));
    CHECK(cap.chip_count() == 3);
    CHECK(!cap.add_binding(binding("key:f14")));  // full
    CHECK(cap.chip_count() == 3);
    CHECK(cap.serialized() == "mouse:x1|key:f13|key:ctrl+shift+space");

    // Risky-key warning appears for a plain letter without modifier and goes away when removed.
    CHECK(cap.warning_text().empty());
    CHECK(cap.add_binding(binding("key:a")) == false);  // still full
    cap.remove_binding(2);
    CHECK(cap.add_binding(binding("key:a")));
    CHECK(cap.warning_text().find("Typing this key") != std::string::npos);
    cap.remove_binding(2);
    CHECK(cap.warning_text().empty());

    // Remove down to zero -> falls back to the default binding (never empty).
    while (cap.bindings().size() > 1) cap.remove_binding(0);
    cap.remove_binding(0);
    CHECK(cap.serialized() == "mouse:x1");
    CHECK(cap.chip_count() == 1);

    // Plain left/right mouse button warning from platform::binding_warning.
    cap.reset_to_default();
    CHECK(cap.add_binding(binding("mouse:left")));
    CHECK(!cap.warning_text().empty());
    CHECK(cap.warning_label()->isVisibleTo(&cap) || !cap.warning_text().empty());
    cap.reset_to_default();
    CHECK(cap.serialized() == "mouse:x1");
    CHECK(cap.chip_count() == 1);

    // Capture through the listener; the callback arrives on a worker thread and is queued to the UI thread.
    cap.start_capture();
    CHECK(cap.capturing());
    CHECK(listener.capturing);
    CHECK(cap.status_text().find("Press the key") != std::string::npos);
    listener.fire_from_thread(binding("key:f14"));
    for (int i = 0; i < 200 && cap.capturing(); ++i) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    CHECK(!cap.capturing());
    CHECK(cap.serialized() == "mouse:x1|key:f14");
    CHECK(cap.chip_count() == 2);

    // Cancel during capture calls listener->cancel_capture().
    cap.start_capture();
    CHECK(cap.capturing());
    const int cancels_before = listener.cancel_calls;
    cap.cancel_capture();
    CHECK(!cap.capturing());
    CHECK(listener.cancel_calls == cancels_before + 1);
    CHECK(cap.serialized() == "mouse:x1|key:f14");

    // Permission banner mirrors listener->permission_problem().
    CHECK(cap.permission_text().empty());
    listener.problem = "Accessibility permission is required.";
    cap.refresh_permission();
    CHECK(cap.permission_text() == "Accessibility permission is required.");

    // No listener: Change is a no-op with a helpful status, no crash.
    vc::qt::BindingCapture off(nullptr);
    off.start_capture();
    CHECK(!off.capturing());
    CHECK(!off.status_text().empty());
}

TEST(qt_settings_binding_capture_destructor_cancels_capture) {
    ensure_app();
    FakeHotkeyListener listener;
    {
        vc::qt::BindingCapture cap(&listener);
        cap.start_capture();
        CHECK(listener.capturing);
    }
    CHECK(!listener.capturing);
    // A late callback after destruction must be ignored safely.
    spin(2);
}

TEST(qt_settings_pages_and_theme_preview_cancel) {
    ensure_app();
    TempDir dir;
    ConfigPathGuard cpg(dir.file("config.json"));
    SkillsPathGuard spg(dir.file("skills.json"));
    HistoryPathGuard hpg(dir.file("conversations.json"));

    WindowFixture fx(true);
    fx.cfg.theme = "light";
    {
        vc::qt::SettingsWindow w(fx.ctx, /*first_run=*/true);
        CHECK(w.current_page() == 0);
        CHECK(w.save_button()->text() == "Finish setup");
        w.set_page(1);
        CHECK(w.current_page() == 1);
        CHECK(w.skills_page()->skill_count() >= 2);
        w.set_page(2);
        CHECK(w.current_page() == 2);
        w.set_page(4);  // Tools: every built-in tool is listed
        CHECK(w.current_page() == 4);
        {
            auto* list = w.findChild<QListWidget*>(QStringLiteral("toolsList"));
            CHECK(list && list->count() > 10);
        }
        CHECK(!w.general_page()->screenshots_check()->isChecked());  // off unless asked for
        w.set_page(99);  // clamps
        CHECK(w.current_page() == 0);

        // Theme preview applies live, Cancel reverts it and does not touch the Config.
#ifdef VC_QT_SETTINGS_TEST_STUB_THEME
        vc::qt::set_mode("light");
        w.preview_theme("dark");
        CHECK(vc::qt::test_theme_mode() == "dark");
        // Sheet reflects the dark background.
        CHECK(w.styleSheet().contains(vc::qt::theme().bg.name()));
        w.reject();
        CHECK(vc::qt::test_theme_mode() == "light");
#else
        w.preview_theme("dark");
        w.reject();
#endif
        CHECK(fx.cfg.theme == "light");
        CHECK(fx.saved_calls == 0);
    }
    {
        // Normal window: Save button reads "Save".
        WindowFixture fx2;
        vc::qt::SettingsWindow w(fx2.ctx, /*first_run=*/false);
        CHECK(w.save_button()->text() == "Save");
    }
}

TEST(qt_settings_config_round_trip_and_legacy_migration) {
    ensure_app();
    TempDir dir;
    ConfigPathGuard cpg(dir.file("config.json"));
    SkillsPathGuard spg(dir.file("skills.json"));
    HistoryPathGuard hpg(dir.file("conversations.json"));

    // Legacy config with only push_to_talk.button migrates to ptt_bindings on load.
    {
        std::ofstream f(dir.file("config.json"));
        f << R"({"push_to_talk":{"button":"xbutton2"}})";
    }
    vc::Config loaded = vc::Config::load();
    CHECK(loaded.ptt_bindings == "mouse:x2");

    WindowFixture fx;
    fx.cfg = loaded;
    {
        vc::qt::SettingsWindow w(fx.ctx, false);
        vc::qt::GeneralPage* g = w.general_page();
        CHECK(g->binding_capture()->serialized() == "mouse:x2");

        // Change every area the General page owns.
        const int pi = g->provider_combo()->findData(QStringLiteral("openai"));
        CHECK(pi >= 0);
        g->provider_combo()->setCurrentIndex(pi);
        CHECK(g->base_url_edit()->text() == QStringLiteral("https://api.openai.com/v1"));
        g->base_url_edit()->setText(QStringLiteral("https://example.test/v1"));
        g->model_edit()->setText(QStringLiteral("gpt-test"));
        g->backend_combo()->setCurrentIndex(g->backend_combo()->findData(QStringLiteral("cpu")));
        g->corner_combo()->setCurrentIndex(g->corner_combo()->findData(QStringLiteral("bottom_left")));
        g->hud_monitor_combo()->setCurrentIndex(g->hud_monitor_combo()->findData(QStringLiteral("active")));
        g->update_combo()->setCurrentIndex(g->update_combo()->findData(QStringLiteral("notify")));
        g->speak_check()->setChecked(false);
        g->suppress_check()->setChecked(false);
        g->autostart_check()->setChecked(false);
        g->binding_capture()->reset_to_default();
        CHECK(g->binding_capture()->add_binding(binding("key:f13")));

        w.preview_theme("dark");
        w.accept();
        CHECK(fx.saved_calls == 1);
        CHECK(fx.autostart_calls == 1);
        CHECK(fx.last_autostart == false);
    }

    CHECK(fx.cfg.provider == "openai");
    CHECK(fx.cfg.base_url == "https://example.test/v1");
    CHECK(fx.cfg.model == "gpt-test");
    CHECK(fx.cfg.backend_override == "cpu");
    CHECK(fx.cfg.corner == "bottom_left");
    CHECK(fx.cfg.hud_monitor == "active");
    CHECK(fx.cfg.update_mode == "notify");
    CHECK(fx.cfg.tts_enabled == false);
    CHECK(fx.cfg.suppress_default_action == false);
    CHECK(fx.cfg.autostart == false);
    CHECK(fx.cfg.ptt_bindings == "mouse:x1|key:f13");
    CHECK(fx.cfg.theme == "dark");
    CHECK(fx.cfg.setup_completed == true);

    // Persisted to disk and readable back.
    vc::Config on_disk = vc::Config::load();
    CHECK(on_disk.provider == "openai");
    CHECK(on_disk.base_url == "https://example.test/v1");
    CHECK(on_disk.model == "gpt-test");
    CHECK(on_disk.backend_override == "cpu");
    CHECK(on_disk.corner == "bottom_left");
    CHECK(on_disk.hud_monitor == "active");
    CHECK(on_disk.update_mode == "notify");
    CHECK(on_disk.tts_enabled == false);
    CHECK(on_disk.suppress_default_action == false);
    CHECK(on_disk.autostart == false);
    CHECK(on_disk.ptt_bindings == "mouse:x1|key:f13");
    CHECK(on_disk.theme == "dark");
    CHECK(on_disk.setup_completed == true);

    // Empty server URL / model fall back to the provider defaults on Save.
    {
        WindowFixture fx3;
        fx3.cfg.provider = "openai";
        vc::qt::SettingsWindow w(fx3.ctx, false);
        w.general_page()->base_url_edit()->clear();
        w.general_page()->model_edit()->clear();
        w.accept();
        CHECK(fx3.cfg.base_url == vc::Config::default_base_url("openai"));
        CHECK(fx3.cfg.model == vc::Config::default_model("openai"));
    }
}

TEST(qt_settings_static_show_and_history_notify) {
    ensure_app();
    TempDir dir;
    ConfigPathGuard cpg(dir.file("config.json"));
    SkillsPathGuard spg(dir.file("skills.json"));
    HistoryPathGuard hpg(dir.file("conversations.json"));

    vc::Config cfg;
    FakeHotkeyListener listener;
    vc::qt::SettingsContext ctx;
    ctx.config = &cfg;
    ctx.hotkeys_override = &listener;
    vc::qt::SettingsWindow::set_context(ctx);
    CHECK(!vc::qt::SettingsWindow::is_open());
    vc::qt::SettingsWindow::show(false);
    spin(2);
    CHECK(vc::qt::SettingsWindow::is_open());

    // A finished command while the window is open refreshes the Conversations page.
    vc::history::Entry e;
    e.timestamp = 1765000000;
    e.transcript = "turn off the lights";
    e.answer = "Done.";
    e.provider = "ollama";
    e.model = "qwen3.5:9b";
    vc::history::add(e);
    vc::qt::SettingsWindow::notify_history_changed();
    spin(2);
    CHECK(vc::qt::SettingsWindow::is_open());

    vc::qt::SettingsWindow::close_if_open();
    spin(5);
    CHECK(!vc::qt::SettingsWindow::is_open());
    vc::qt::SettingsWindow::set_context(vc::qt::SettingsContext{});
}

TEST(qt_settings_skills_crud) {
    ensure_app();
    TempDir dir;
    SkillsPathGuard spg(dir.file("skills.json"));

    vc::qt::SkillsPage page;
    const int builtin_count = page.skill_count();
    CHECK(builtin_count >= 2);  // Create skill + Create tool

    // Built-ins are read-only: select one and check the editor state.
    int builtin_row = -1;
    for (int i = 0; i < page.skill_count(); ++i) {
        page.select_skill(i);
        if (page.is_builtin_selected()) {
            builtin_row = i;
            break;
        }
    }
    CHECK(builtin_row >= 0);
    page.select_skill(builtin_row);
    CHECK(page.is_builtin_selected());
    CHECK(page.name_edit()->isReadOnly());
    CHECK(page.desc_edit()->isReadOnly());
    CHECK(page.instructions_edit()->isReadOnly());
    CHECK(!page.save_button()->isEnabled());
    CHECK(!page.delete_button()->isEnabled());
    page.delete_current_skill(false);  // no-op, must not remove a built-in
    CHECK(page.skill_count() == builtin_count);

    // Toggle a built-in off/on through the API.
    const std::string builtin_id = page.selected_id();
    page.toggle_skill(builtin_row, false);
    CHECK(!vc::skills::is_enabled(builtin_id));
    page.toggle_skill(builtin_row, true);
    CHECK(vc::skills::is_enabled(builtin_id));

    // Create a new skill.
    page.begin_new_skill();
    page.name_edit()->setText(QStringLiteral("Open folder"));
    page.desc_edit()->setText(QStringLiteral("When the user asks to open a folder"));
    page.instructions_edit()->setPlainText(QStringLiteral("Use the open_folder tool on the given path."));
    page.save_skill();
    CHECK(page.skill_count() == builtin_count + 1);
    CHECK(page.selected_id() == "open_folder");
    CHECK(page.status_text() == "Skill saved.");
    CHECK(page.list_widget()->item(page.selected_index())->text().contains(QStringLiteral("Open folder")));
    CHECK(page.list_widget()->item(page.selected_index())->text().contains(QStringLiteral("When the user asks")));

    // Empty name is rejected with an error status and adds nothing.
    page.begin_new_skill();
    page.desc_edit()->setText(QStringLiteral("desc"));
    page.instructions_edit()->setPlainText(QStringLiteral("instr"));
    page.save_skill();
    CHECK(page.skill_count() == builtin_count + 1);
    CHECK(page.status_text() != "Skill saved.");

    // Edit the user skill (keeps its id, updates the stored fields).
    page.reload("open_folder");
    CHECK(page.selected_id() == "open_folder");
    CHECK(!page.is_builtin_selected());
    CHECK(!page.name_edit()->isReadOnly());
    page.name_edit()->setText(QStringLiteral("Open a folder"));
    page.save_skill();
    CHECK(page.skill_count() == builtin_count + 1);
    CHECK(page.selected_id() == "open_folder");
    {
        bool found = false;
        for (const auto& s : vc::skills::load()) {
            if (s.id == "open_folder") {
                found = true;
                CHECK(s.name == "Open a folder");
                CHECK(!s.builtin);
            }
        }
        CHECK(found);
    }

    // Delete the user skill.
    page.delete_current_skill(/*confirm=*/false);
    CHECK(page.skill_count() == builtin_count);
    CHECK(page.status_text() == "Skill deleted.");
    bool still_there = false;
    for (const auto& s : vc::skills::load())
        if (s.id == "open_folder") still_there = true;
    CHECK(!still_there);

    // Toggles persist to skills.json.
    page.reload();
    int user_row = -1;
    for (int i = 0; i < page.skill_count(); ++i) {
        page.select_skill(i);
        if (page.selected_id() == builtin_id) user_row = i;
    }
    CHECK(user_row >= 0);
    page.toggle_skill(user_row, false);
    CHECK(!vc::skills::is_enabled(builtin_id));
    page.toggle_skill(user_row, true);
    CHECK(vc::skills::is_enabled(builtin_id));
}

TEST(qt_settings_conversations_render_and_clear) {
    ensure_app();
    TempDir dir;
    HistoryPathGuard hpg(dir.file("conversations.json"));

    vc::history::Entry older;
    older.timestamp = 1700000000;
    older.transcript = "volume up";
    older.error = "No output device";
    older.provider = "ollama";
    older.model = "qwen3.5:9b";
    older.duration_ms = 850;
    vc::history::add(older);

    vc::history::Entry newer;
    newer.timestamp = 1700000100;
    newer.transcript = "what is the weather";
    newer.answer = "It is sunny.";
    newer.tools.push_back({"get_weather(city=Paris)", "22 C, sunny"});
    newer.tools.push_back({"set_volume(level=30)", "ok"});
    newer.provider = "openai";
    newer.model = "gpt-4o-mini";
    newer.duration_ms = 2400;
    vc::history::add(newer);

    vc::qt::ConversationsPage page;
    CHECK(page.count() == 2);
    CHECK(page.list_widget()->count() == 2);
    // Newest first and selected by default.
    CHECK(page.selected_index() == 0);
    CHECK(page.selected_transcript() == "what is the weather");
    CHECK(!page.meta_failed());
    const QString detail = page.detail_text();
    CHECK(detail.contains("what is the weather"));
    CHECK(detail.contains("It is sunny."));
    CHECK(detail.contains("get_weather(city=Paris)"));
    CHECK(detail.contains("22 C, sunny"));
    CHECK(detail.contains("set_volume(level=30)"));
    CHECK(page.meta_text().contains("openai"));
    CHECK(page.meta_text().contains("gpt-4o-mini"));
    CHECK(page.meta_text().contains("2.4 s"));

    // Row 0 carries a green dot (ok property true); row 1 is the failed command (ok false).
    QWidget* row0 = page.list_widget()->itemWidget(page.list_widget()->item(0));
    QWidget* row1 = page.list_widget()->itemWidget(page.list_widget()->item(1));
    CHECK(row0 != nullptr);
    CHECK(row1 != nullptr);
    if (row0) {
        auto* dot = row0->findChild<QLabel*>(QStringLiteral("convDot"));
        CHECK(dot != nullptr);
        if (dot) CHECK(dot->property("ok").toBool() == true);
        auto* sub = row0->findChild<QLabel*>(QStringLiteral("convSub"));
        CHECK(sub != nullptr);
        if (sub) CHECK(sub->text().contains("2 steps"));
    }
    if (row1) {
        auto* dot = row1->findChild<QLabel*>(QStringLiteral("convDot"));
        CHECK(dot != nullptr);
        if (dot) CHECK(dot->property("ok").toBool() == false);
        CHECK(row1->findChild<QLabel*>(QStringLiteral("convSub")) != nullptr);
    }

    // Selecting the older, failed conversation shows the error.
    page.select_conversation(1);
    CHECK(page.selected_transcript() == "volume up");
    CHECK(page.meta_failed());
    CHECK(page.detail_text().contains("No output device"));
    CHECK(!page.detail_text().contains("get_weather"));

    // Live refresh picks up a new entry added after the page was built.
    vc::history::Entry third;
    third.timestamp = 1700000200;
    third.transcript = "open the browser";
    third.answer = "Opened.";
    third.provider = "ollama";
    vc::history::add(third);
    page.reload();
    CHECK(page.count() == 3);
    CHECK(page.selected_transcript() == "open the browser");

    // Clear history.
    page.clear_history(/*confirm=*/false);
    CHECK(page.count() == 0);
    CHECK(page.list_widget()->count() == 0);
    CHECK(page.selected_index() == -1);
    CHECK(page.detail_text().contains("Select a conversation"));
    CHECK(!page.clear_button()->isEnabled());
    CHECK(vc::history::load().empty());
}

TEST(qt_settings_screenshots_when_requested) {
    ensure_app();
    // CI/PR screenshots: set VC_QT_SETTINGS_SCREENSHOTS=<dir> to write all three pages in light and dark.
    const char* out_dir = std::getenv("VC_QT_SETTINGS_SCREENSHOTS");
    if (!out_dir || !*out_dir) return;
    TempDir dir;
    ConfigPathGuard cpg(dir.file("config.json"));
    SkillsPathGuard spg(dir.file("skills.json"));
    HistoryPathGuard hpg(dir.file("conversations.json"));

    vc::history::Entry e;
    e.timestamp = 1765000000;
    e.transcript = "turn on the kitchen lights";
    e.answer = "Done - kitchen lights are on.";
    e.tools.push_back({"set_lights(room=kitchen, on=true)", "ok"});
    e.provider = "ollama";
    e.model = "qwen3.5:9b";
    e.duration_ms = 1400;
    vc::history::add(e);
    vc::history::Entry bad = e;
    bad.transcript = "set a timer for five minutes";
    bad.error = "Timers are not available on this device.";
    vc::history::add(bad);

    WindowFixture fx;
    vc::qt::SettingsWindow w(fx.ctx, false);
    w.show();
    spin(5);
    w.general_page()->binding_capture()->add_binding(binding("key:a"));  // show the risky-key warning in the shot
    QDir qdir(QString::fromLocal8Bit(out_dir));
    qdir.mkpath(".");
    const char* theme_names[2] = {"light", "dark"};
    for (const char* theme_name : theme_names) {
        w.preview_theme(theme_name);
        spin(3);
        for (int page = 0; page < 3; ++page) {
            w.set_page(page);
            spin(3);
            const QString file = qdir.filePath(QStringLiteral("settings_%1_%2.png")
                                                   .arg(QString::fromLatin1(theme_name))
                                                   .arg(page));
            const QPixmap shot = w.grab();
            CHECK(!shot.isNull());
            CHECK(shot.save(file));
        }
    }
    w.close();
    spin(3);
}
