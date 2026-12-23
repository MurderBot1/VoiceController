// Qt 6 desktop entry point for macOS and Linux (A09 qt-shell).
// CLI/diagnostic modes mirror src/cli.cpp on Windows: --version, --bench <backend>, --say, --show-hud, --show-confirm.
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMetaObject>
#include <QSocketNotifier>
#include <QString>
#include <QTimer>

#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <csignal>
#include <chrono>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#if defined(VC_HAVE_LAYER_SHELL) && defined(Q_OS_LINUX)
#include <LayerShellQt/Shell>
#endif
#if defined(VC_HAVE_SINGLE_INSTANCE)
#include "install/single_instance.h"
#endif
#if defined(VC_HAVE_UNIX_UPDATER)
#include "install/installer.h"
#endif

#include "app/config.h"
#include "core/assistant.h"
#include "core/services.h"
#include "posix/teach_unix.h"
#include "hw/backend_select.h"
#include "posix/env_path.h"
#include "qt/capture_ui.h"
#include "qt/confirm_dialog.h"
#include "qt/hud_overlay.h"
#include "qt/qt_frontend.h"
#include "qt/settings_window.h"
#include "qt/teach_window.h"
#include "qt/theme.h"
#include "speech/speech_engine.h"
#include "tools/plugins.h"
#include "util.h"
#include "version.h"

namespace {

bool is_dev_build() { return std::string(VC_VERSION_STRING) == "0.0.0"; }

std::vector<float> resample_linear_local(const std::vector<float>& in, int from_rate, int to_rate) {
    if (in.empty() || from_rate <= 0 || to_rate <= 0 || from_rate == to_rate) return in;
    const double ratio = static_cast<double>(from_rate) / static_cast<double>(to_rate);
    const size_t out_n = static_cast<size_t>(in.size() / ratio);
    std::vector<float> out(out_n, 0.0f);
    for (size_t i = 0; i < out_n; ++i) {
        const double src = i * ratio;
        const size_t i0 = static_cast<size_t>(src);
        const double frac = src - static_cast<double>(i0);
        const size_t i1 = std::min(i0 + 1, in.size() - 1);
        out[i] = static_cast<float>(in[i0] * (1.0 - frac) + in[i1] * frac);
    }
    return out;
}

// Child-process benchmark: warm STT latency on one backend. Printed as "BENCH_MS <n>" (used by Assistant).
int run_bench(const std::string& name) {
    vc::Backend b = vc::Backend::Cpu;
    if (!vc::backend_from_name(name, &b)) {
        std::cout << "usage: --bench <cuda|coreml|cpu>" << std::endl;
        return 1;
    }
    vc::SpeechEngine eng;
    auto r = eng.init({b}, true);
    if (!r.ok || r.backend != b) {
        std::cout << "BENCH_FAIL " << r.error << std::endl;
        return 2;
    }
    std::vector<float> speech;
    int rate = 0;
    if (!eng.synthesize("Open notepad and type hello world, then turn the volume down to thirty percent.", 3, 1.0f,
                        speech, rate)) {
        std::cout << "BENCH_FAIL tts" << std::endl;
        return 3;
    }
    auto pcm = resample_linear_local(speech, rate, 16000);
    eng.transcribe(pcm);  // warm-up (graph compilation, allocator)
    std::vector<long long> times;
    for (int i = 0; i < 3; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        eng.transcribe(pcm);
        times.push_back(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    }
    std::sort(times.begin(), times.end());
    std::cout << "BENCH_MS " << times[1] << std::endl;
    return 0;
}

// Stable per-user local-socket name for the dev-only `--say` bridge (parity with WM_COPYDATA on Windows).
QString say_server_name() {
    return QStringLiteral("VoiceControllerSay-") +
           QString::number(static_cast<qulonglong>(qHash(QDir::homePath())));
}

int run_say(int argc, char** argv, const std::string& text) {
    if (!is_dev_build()) {
        std::cout << "--say is only available in development builds" << std::endl;
        return 1;
    }
    if (text.empty()) {
        std::cout << "usage: --say <text>" << std::endl;
        return 1;
    }
    QCoreApplication app(argc, argv);
    QLocalSocket sock;
    sock.connectToServer(say_server_name());
    if (!sock.waitForConnected(500)) {
        std::cout << "VoiceController is not running" << std::endl;
        return 1;
    }
    sock.write(text.data(), static_cast<qint64>(text.size()));
    sock.flush();
    sock.waitForBytesWritten(500);
    sock.disconnectFromServer();
    std::cout << "sent" << std::endl;
    return 0;
}

int run_show_hud(QApplication& app, vc::Config& cfg, const std::vector<std::string>& args) {
    for (size_t i = 1; i < args.size(); ++i)
        if (args[i] == "light" || args[i] == "dark" || args[i] == "system") cfg.theme = args[i];
    vc::qt::set_mode(cfg.theme);
    vc::qt::HudOverlay hud;
    hud.configure(cfg.corner, cfg.opacity, cfg.hud_monitor);
    hud.set_handlers([&hud](int id) { hud.remove_card(id); },
                     [&hud](int id) { hud.set_selected(hud.selected() == id ? 0 : id); });
    hud.show_card(1, vc::core::CardKind::Done, "Done", "\"Turn the volume down to thirty percent\"",
                  "Volume set to 30 percent.");
    hud.show_card(2, vc::core::CardKind::Done, "Done", "\"Open notepad and type hello world\"",
                  "Opened Notepad and typed it.", vc::qt::HudOverlay::kHourMs, 3);
    hud.show_card(3, vc::core::CardKind::Error, "Something went wrong",
                  "\"Search google for weather in Seattle\"", "Can't reach Ollama at http://localhost:11434");
    hud.show_card(4, vc::core::CardKind::Thinking, "Thinking...", "\"What's using all my memory?\"");
    hud.set_selected(2);
    QTimer::singleShot(25000, &app, &QCoreApplication::quit);
    return app.exec();
}

int run_show_confirm(QApplication& app, vc::Config& cfg) {
    vc::qt::set_mode(cfg.theme);
    const bool allowed = vc::qt::show_confirm_dialog("Run PowerShell:\nRemove-Item C:\\Temp\\old-logs -Recurse");
    std::cout << (allowed ? "ALLOWED" : "DENIED") << std::endl;
    return 0;
}

// Signing out, shutting down or `kill`: quit through the event loop, so a running recording is finished and saved
// (the WM_ENDSESSION of the Windows app). The handler only writes a byte; the notifier does the work.
int g_signal_fd[2] = {-1, -1};

void on_terminate_signal(int) {
    const char c = 1;
    (void)!::write(g_signal_fd[0], &c, 1);
}

void quit_on_signals(QApplication& app) {
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, g_signal_fd) != 0) return;
    auto* notifier = new QSocketNotifier(g_signal_fd[1], QSocketNotifier::Read, &app);
    QObject::connect(notifier, &QSocketNotifier::activated, &app, [notifier] {
        notifier->setEnabled(false);
        QCoreApplication::quit();
    });
    for (int sig : {SIGTERM, SIGINT, SIGHUP}) std::signal(sig, on_terminate_signal);
}

}  // namespace

int main(int argc, char** argv) {
    vc::platform::add_user_bin_dirs();  // before any thread exists
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);

    if (!args.empty()) {
        const std::string& a = args[0];
        if (a == "--version") {
            std::cout << "VoiceController " VC_VERSION_STRING << std::endl;
            return 0;
        }
        if (a == "--bench") return run_bench(args.size() >= 2 ? args[1] : "");
        if (a == "--say") {
            std::string text;
            for (size_t i = 1; i < args.size(); ++i) text += (text.empty() ? "" : " ") + args[i];
            return run_say(argc, argv, text);
        }
    }

#if defined(VC_HAVE_LAYER_SHELL) && defined(Q_OS_LINUX)
    LayerShellQt::Shell::useLayerShell();
#endif

    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("VoiceController"));
    app.setQuitOnLastWindowClosed(false);
    vc::qt::install_capture_ui();

    vc::Config cfg = vc::Config::load();

    if (!args.empty() && args[0] == "--show-hud") return run_show_hud(app, cfg, args);
    if (!args.empty() && args[0] == "--show-confirm") return run_show_confirm(app, cfg);

    bool relaunch = false, post_update = false;
    for (const auto& a : args) {
        if (a == "--restarted" || a == "--post-update") relaunch = true;
        if (a == "--post-update") post_update = true;
    }

    vc::qt::set_mode(cfg.theme);

    vc::qt::QtFrontend frontend(cfg);

#if defined(VC_HAVE_SINGLE_INSTANCE)
    // Single instance: a second launch asks the primary to show Settings. After a self-restart/update the previous
    // process may still be exiting, so retry briefly (like the Windows mutex loop in src/main.cpp).
    vc::install::SingleInstance single;
    const bool primary = single.acquire(
        [&frontend] {
            QMetaObject::invokeMethod(
                &frontend, [&frontend] { frontend.open_settings(false); }, Qt::QueuedConnection);
        },
        relaunch ? 10000 : 0);
    if (!primary) {
        single.notify_primary();
        return 0;
    }
#else
    (void)relaunch;
#endif

    vc::qt::install_teach_ui();
    frontend.install_services(post_update);
    vc::core::Assistant assistant(frontend, cfg);
    frontend.attach_assistant(&assistant);

    // Wire the Settings window once (A10) to the live Config, the Assistant and the host hooks.
    {
        vc::qt::SettingsContext sctx;
        sctx.config = &cfg;
        sctx.assistant = &assistant;
        sctx.hardware = &frontend.hardware();
        auto engine = std::make_shared<std::string>(cfg.backend_override);
        sctx.on_saved = [&frontend, &cfg, engine] {
            const bool changed = *engine != cfg.backend_override;
            *engine = cfg.backend_override;
            frontend.settings_saved(changed);
        };
        sctx.reload_tools = [&assistant] {
            vc::plugins::load_into(assistant.registry());
            assistant.reload_mcp();
        };
#if defined(VC_HAVE_UNIX_UPDATER)
        sctx.set_autostart = [](bool on) {
            if (!on || !is_dev_build()) vc::install::set_autostart(on);  // never start a local build at login
        };
#endif
        vc::qt::SettingsWindow::set_context(std::move(sctx));
    }

    QObject::connect(&app, &QCoreApplication::aboutToQuit, [&] {
        vc::teach::unix_rec::shutdown();  // discards a recording in progress
        frontend.shutdown();
        assistant.shutdown();
    });

    vc::log("VoiceController v%s started (%s)", VC_VERSION_STRING, is_dev_build() ? "dev build" : "installed");
#if defined(VC_HAVE_UNIX_UPDATER)
    std::thread([] { vc::install::cleanup_old_exe(); }).detach();
    // The AppImage has no installer, so give it its application menu entry (the Start menu shortcut on Windows).
    if (!is_dev_build() && qEnvironmentVariableIsSet("APPIMAGE")) vc::install::create_start_menu_shortcut();
#endif

    // Dev-only `--say` bridge: receive typed commands from a second invocation (parity with WM_COPYDATA).
    QLocalServer say_server;
    if (is_dev_build()) {
        const QString name = say_server_name();
        QLocalServer::removeServer(name);
        if (say_server.listen(name)) {
            QObject::connect(&say_server, &QLocalServer::newConnection, &app, [&] {
                while (QLocalSocket* s = say_server.nextPendingConnection()) {
                    auto deliver = [s, &assistant] {
                        const std::string text = s->readAll().toStdString();
                        if (text.empty()) return;
                        assistant.submit_text(text);
                        s->disconnectFromServer();
                    };
                    QObject::connect(s, &QLocalSocket::readyRead, &app, [deliver] { deliver(); });
                    // The bytes may already have arrived before readyRead was connected.
                    QTimer::singleShot(0, s, deliver);
                    QObject::connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
                }
            });
        }
    }

    quit_on_signals(app);
    assistant.start();
    return app.exec();
}
