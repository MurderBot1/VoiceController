#include "app/app.h"

#include <objbase.h>
#include <shellapi.h>

#include <chrono>
#include <future>

#include "agent/history.h"
#include "agent/skills.h"
#include "agent/types.h"
#include "app/secrets.h"
#include "hw/backend_select.h"
#include "input/mouse_hook.h"
#include "install/installer.h"
#include "install/provision.h"
#include "tools/win_util.h"
#include "ui/confirm.h"
#include "ui/settings.h"
#include "ui/theme.h"
#include "ui/setup_progress.h"
#include "util.h"
#include "version.h"

namespace vc {
namespace {
constexpr UINT kCmdQuit = 1001;
constexpr UINT kCmdOpenLogs = 1002;
constexpr UINT kCmdOpenFolder = 1003;
constexpr UINT kCmdToggleTts = 1004;
constexpr UINT kCmdSettings = 1005;
constexpr UINT kCmdCheckUpdate = 1006;
constexpr UINT kCmdInstallUpdate = 1007;
constexpr UINT kCmdRepair = 1008;

constexpr UINT_PTR kTimerUpdateFirst = 101;   // one-shot shortly after startup
constexpr UINT_PTR kTimerUpdatePeriodic = 102;  // every 6 hours
constexpr UINT_PTR kTimerApplyUpdate = 103;   // retry applying while busy
}  // namespace

App::App() = default;

App::~App() {
    quitting_ = true;
    player_.stop();
    if (init_thread_.joinable()) init_thread_.join();
    if (worker_.joinable()) worker_.join();
    if (update_thread_.joinable()) update_thread_.join();
}

int App::run(HINSTANCE inst) {
    inst_ = inst;
    cfg_ = Config::load();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::wstring cmdline = GetCommandLineW();
    post_update_ = cmdline.find(L"--post-update") != std::wstring::npos;

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"VoiceControllerMain";
    RegisterClassExW(&wc);
    hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"VoiceController", 0, 0, 0, 0, 0, nullptr, nullptr, inst, this);
    if (!hwnd_) return 1;
    set_ui_window(hwnd_);
    taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");

    if (!overlay_.create(inst)) log("overlay creation failed");
    overlay_.set_level_source([this] { return recorder_.level(); });
    tray_.create(hwnd_, WM_VC_TRAY);
    apply_config();
    log("VoiceController v%s started (%s)", VC_VERSION_STRING, install::is_dev_build() ? "dev build" : "installed");

    std::thread([] { install::cleanup_old_exe(); }).detach();

    if (!mouse_hook::start(hwnd_, WM_VC_PTT)) {
        set_status(HudKind::Error, L"Mouse hook failed", L"", L"Push-to-talk is unavailable.", 6);
        tray_.set_icon(Tray::Icon::Error);
    }
    agent_ = std::make_unique<agent::Agent>(cfg_.max_tool_steps, registry_);
    tools::register_builtin_tools(registry_);

    begin_startup();

    // Update checks: shortly after start, then every 6 hours.
    if (!install::is_dev_build() && cfg_.update_mode != "off") {
        SetTimer(hwnd_, kTimerUpdateFirst, 20 * 1000, nullptr);
        SetTimer(hwnd_, kTimerUpdatePeriodic, 6 * 60 * 60 * 1000, nullptr);
    }

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (HWND sw = SettingsWindow::handle(); sw && IsDialogMessageW(sw, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    mouse_hook::stop();
    return 0;
}

// First-run / repair flow, then load the speech engine.
void App::begin_startup() {
    hw_ = detect_hardware();
    log("hardware: %s", describe_hardware(hw_).c_str());

    // Backends that failed on an older app version get a fresh chance after an update.
    if (cfg_.failed_backends_app_version != VC_VERSION_STRING) {
        cfg_.failed_backends.clear();
        cfg_.failed_backends_app_version = VC_VERSION_STRING;
        cfg_.save();
    }

    bool components = provision::pack_installed(Backend::Cpu) && provision::stt_installed() && provision::tts_installed();
    if (cfg_.setup_completed && components) {
        if (post_update_) set_status(HudKind::Info, L"Updated to v" + widen(VC_VERSION_STRING), L"", L"Loading speech models...", 4);
        else set_status(HudKind::Info, L"VoiceController is running", L"", L"Loading speech models...", 3);
        init_speech_async();
        return;
    }

    // Not set up yet (or something was deleted): download components with a progress window.
    auto chain = plan_backends(hw_, cfg_);
    SetupProgress::run(inst_, chain, [this](bool ok, std::vector<Backend> unavailable) {
        if (!ok) { DestroyWindow(hwnd_); return; }
        for (Backend b : unavailable) cfg_.failed_backends.push_back(backend_name(b));
        cfg_.save();
        init_speech_async();
        if (!cfg_.setup_completed) open_settings(true);
    });
}

void App::apply_config() {
    ui::set_mode(cfg_.theme);
    mouse_hook::configure(cfg_.ptt_button, cfg_.suppress_default_action);
    overlay_.configure(cfg_.corner, cfg_.opacity, cfg_.hud_monitor);
}

void App::set_status(HudKind kind, const std::wstring& status, const std::wstring& transcript,
                     const std::wstring& detail, double autohide) {
    overlay_.show(kind, status, transcript, detail, autohide);
}

void App::init_speech_async() {
    if (init_thread_.joinable()) init_thread_.join();
    init_thread_ = std::thread([this] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);

        // A crash while a GPU backend was initialising leaves a marker: treat that backend as failed.
        if (!cfg_.backend_attempt.empty()) {
            log("previous launch died while starting backend '%s'; marking it failed", cfg_.backend_attempt.c_str());
            cfg_.failed_backends.push_back(cfg_.backend_attempt);
            cfg_.backend_attempt.clear();
            cfg_.save();
        }
        auto chain = plan_backends(hw_, cfg_);

        // Repair/refresh: fetch any missing runtime pack or model (silent when everything is already present).
        std::atomic<bool> never{false};
        auto ens = provision::ensure_all(chain, [this](const std::string& what, double f) {
            char pct[16] = "";
            if (f >= 0) snprintf(pct, sizeof(pct), "  %.0f%%", f * 100);
            std::wstring w = widen(what + pct);
            ui_post([this, w] { set_status(HudKind::Info, L"Setting up speech", L"", w); });
        }, &quitting_, &never);
        for (Backend b : ens.unavailable) {
            cfg_.failed_backends.push_back(backend_name(b));
            chain = plan_backends(hw_, cfg_);
        }

        chain = plan_backends(hw_, cfg_);
        run_benchmarks_if_needed(chain);
        chain = order_by_bench(chain, cfg_);

        Backend first = chain.front();
        for (Backend b : chain)
            if (provision::pack_installed(b)) { first = b; break; }
        if (first != Backend::Cpu) { cfg_.backend_attempt = backend_name(first); cfg_.save(); }

        auto r = speech_.init(chain, cfg_.tts_enabled);

        for (Backend b : r.newly_failed) cfg_.failed_backends.push_back(backend_name(b));
        cfg_.backend_attempt.clear();
        if (r.ok) cfg_.last_backend = backend_name(r.backend);
        cfg_.save();

        if (r.needs_restart && !quitting_) {
            log("backend failed after load; relaunching to try the next one");
            ui_post([this] { relaunch(); });
            return;
        }
        ui_post([this, r] {
            if (!r.ok) {
                set_status(HudKind::Error, L"Speech engine failed", L"", widen(r.error + " - use tray > Repair downloads"), 10);
                tray_.set_icon(Tray::Icon::Error);
                tray_.set_tooltip(L"VoiceController - speech unavailable");
                return;
            }
            speech_ready_ = true;
            log("APP READY: backend=%s", backend_name(r.backend));
            std::string gpu = hw_.best() ? hw_.best()->name : "";
            backend_text_ = std::string("Parakeet STT on ") + backend_label(r.backend);
            if (r.backend != Backend::Cpu && !gpu.empty()) backend_text_ += " (" + gpu + ")";
            tray_.set_tooltip(widen("VoiceController - " + backend_text_));
            set_status(HudKind::Info, L"Ready", L"", L"Hold the mouse side button and speak.  " + widen(backend_text_), 4);
        });
    });
}

void App::relaunch(const wchar_t* flag) {
    std::wstring cmd = L"\"" + exe_path().wstring() + L"\" " + flag;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        DestroyWindow(hwnd_);
    }
}

LRESULT CALLBACK App::wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto* a = reinterpret_cast<App*>(((CREATESTRUCTW*)l)->lpCreateParams);
        a->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)a);
    }
    auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (self) return self->handle(m, w, l);
    return DefWindowProcW(h, m, w, l);
}

LRESULT App::handle(UINT m, WPARAM w, LPARAM l) {
    if (m == taskbar_created_ && m != 0) { tray_.re_add(); return 0; }
    switch (m) {
    case WM_VC_RUN: {
        std::unique_ptr<std::function<void()>> fn(reinterpret_cast<std::function<void()>*>(l));
        if (fn && *fn) (*fn)();
        return 0;
    }
    case WM_VC_PTT: on_ptt(w == 1, (int)l); return 0;
    case WM_VC_TRAY:
        if (LOWORD(l) == WM_RBUTTONUP || LOWORD(l) == WM_CONTEXTMENU || LOWORD(l) == WM_LBUTTONUP) show_menu();
        return 0;
    case WM_TIMER:
        if (w == kTimerUpdateFirst) { KillTimer(hwnd_, kTimerUpdateFirst); check_for_updates(false); }
        else if (w == kTimerUpdatePeriodic) check_for_updates(false);
        else if (w == kTimerApplyUpdate) try_apply_pending_update();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case kCmdQuit: DestroyWindow(hwnd_); break;
        case kCmdOpenLogs: ShellExecuteW(nullptr, L"open", (app_dir() / L"logs").c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case kCmdSettings: open_settings(false); break;
        case kCmdOpenFolder: ShellExecuteW(nullptr, L"open", app_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case kCmdToggleTts:
            cfg_.tts_enabled = !cfg_.tts_enabled;
            cfg_.save();
            if (!cfg_.tts_enabled) player_.stop();
            break;
        case kCmdCheckUpdate: check_for_updates(true); break;
        case kCmdInstallUpdate:
            if (pending_.available) check_for_updates(true, true);
            break;
        case kCmdRepair:
            // Forget cached GPU failures and re-run the download/verify step with the progress window.
            cfg_.failed_backends.clear();
            cfg_.save();
            speech_ready_ = false;
            begin_startup();
            break;
        }
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

void App::show_menu() {
    HMENU menu = CreatePopupMenu();
    std::wstring title = L"VoiceController v" + widen(VC_VERSION_STRING);
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, title.c_str());
    if (!backend_text_.empty()) AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, widen(backend_text_).c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    if (pending_.available)
        AppendMenuW(menu, MF_STRING, kCmdInstallUpdate, (L"Install update v" + widen(pending_.version) + L" and restart").c_str());
    AppendMenuW(menu, MF_STRING, kCmdSettings, L"Settings...");
    AppendMenuW(menu, MF_STRING | (cfg_.tts_enabled ? MF_CHECKED : 0), kCmdToggleTts, L"Voice feedback");
    AppendMenuW(menu, MF_STRING, kCmdCheckUpdate, L"Check for updates");
    AppendMenuW(menu, MF_STRING, kCmdRepair, L"Repair downloads");
    AppendMenuW(menu, MF_STRING, kCmdOpenFolder, L"Open data folder");
    AppendMenuW(menu, MF_STRING, kCmdOpenLogs, L"Open logs folder");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdQuit, L"Quit");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void App::on_ptt(bool down, int button) {
    if (down) {
        player_.stop();  // barge-in: pressing the button interrupts speech
        if (recorder_.recording() || busy_) return;
        if (!speech_ready_) {
            set_status(HudKind::Info, L"Still loading speech models...", L"", L"Try again in a moment.", 2.5);
            return;
        }
        std::string err;
        if (!recorder_.start(&err)) {
            set_status(HudKind::Error, L"Microphone error", L"", widen(err), 6);
            return;
        }
        capture_foreground();
        cancel_ = false;
        press_tick_ = GetTickCount64();
        press_button_ = button;
        tray_.set_icon(Tray::Icon::Active);
        set_status(HudKind::Listening, L"Listening...");
        return;
    }
    if (!recorder_.recording() || button != press_button_) return;
    double held_ms = (double)(GetTickCount64() - press_tick_);
    auto samples = recorder_.stop();
    log("PTT released after %.0f ms, captured %.2f s of audio", held_ms, samples.size() / 16000.0);
    tray_.set_icon(Tray::Icon::Idle);
    if (held_ms < cfg_.min_hold_ms) {
        overlay_.hide();
        // The click was swallowed; give the app the side-button click it would have had.
        if (cfg_.suppress_default_action) mouse_hook::replay_click(button);
        return;
    }
    process_clip(std::move(samples));
}

void App::process_clip(std::vector<float> samples) {
    if (cfg_.debug_save_audio) write_wav16((app_dir() / L"last_clip.wav").wstring(), samples, Recorder::kSampleRate);
    if (samples.size() < Recorder::kSampleRate / 5) {  // < 0.2 s of audio
        overlay_.hide();
        return;
    }
    busy_ = true;
    set_status(HudKind::Transcribing, L"Transcribing...");
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this, samples = std::move(samples)] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto t0 = GetTickCount64();
        std::string text = speech_.transcribe(samples);
        log("STT %llu ms: \"%s\"", (unsigned long long)(GetTickCount64() - t0), text.c_str());
        if (text.empty()) {
            ui_post([this] { set_status(HudKind::Info, L"Didn't catch that", L"", L"No speech detected.", 2.5); });
        } else {
            handle_text(text);
        }
        busy_ = false;
    });
}

void App::capture_foreground() {
    fg_ = {};
    HWND fw = GetForegroundWindow();
    if (!fw) return;
    wchar_t title[256] = {};
    GetWindowTextW(fw, title, ARRAYSIZE(title));
    fg_.foreground_title = narrow(title);
    DWORD pid = 0;
    GetWindowThreadProcessId(fw, &pid);
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH];
        DWORD n = MAX_PATH;
        if (QueryFullProcessImageNameW(p, 0, path, &n)) fg_.foreground_process = narrow(std::filesystem::path(path).filename().wstring());
        CloseHandle(p);
    }
}

// Worker thread: transcript -> AI agent (tool-calling loop) -> HUD + spoken answer.
void App::handle_text(const std::string& text) {
    std::wstring quoted = L"“" + widen(text) + L"”";
    ui_post([this, quoted] { set_status(HudKind::Thinking, L"Thinking...", quoted); });

    std::string key = secrets::get_key(cfg_.provider);
    bool needs_key = cfg_.provider != "ollama" && cfg_.provider != "custom";
    if (needs_key && key.empty()) {
        ui_post([this, quoted] {
            set_status(HudKind::Error, L"No API key set", quoted, L"Open Settings from the tray icon and add your key.", 8);
        });
        return;
    }
    auto provider = agent::make_provider(cfg_.provider, cfg_.base_url, cfg_.model, key);

    auto started = std::chrono::steady_clock::now();
    history::Entry entry;
    entry.transcript = text;
    entry.provider = cfg_.provider;
    entry.model = cfg_.model;

    agent::RunHooks hooks;
    hooks.cancel = &cancel_;
    hooks.on_tool = [this, quoted](const std::string&, const std::string& summary) {
        ui_post([this, quoted, summary] { set_status(HudKind::Running, L"Running", quoted, widen(summary)); });
    };
    hooks.on_tool_result = [&entry](const std::string& summary, const std::string& res) { entry.tools.push_back({summary, res}); };
    hooks.confirm = [this](const std::string& what) { return confirm_action(what); };

    fg_.skills_text = skills::prompt_section(skills::load());
    agent_->set_max_steps(cfg_.max_tool_steps);
    auto result = agent_->run(*provider, text, fg_, hooks);

    if (!result.ok && result.rate_limited && cfg_.fallback_to_local && cfg_.provider != "ollama") {
        log("rate limited by %s; falling back to local Ollama (%s)", cfg_.provider.c_str(), cfg_.local_model.c_str());
        ui_post([this, quoted] { set_status(HudKind::Thinking, L"Rate limited - using local model...", quoted); });
        auto local = agent::make_provider("ollama", cfg_.local_base_url, cfg_.local_model, "");
        result = agent_->run(*local, text, fg_, hooks);
        entry.provider = "ollama";
        entry.model = cfg_.local_model;
    }

    if (result.error != "cancelled") {  // remember the exchange for the Conversations screen
        entry.duration_ms = (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        entry.answer = result.ok ? result.answer : "";
        entry.error = result.ok ? "" : (result.error.empty() ? "The request failed" : result.error);
        history::add(entry);
        ui_post([] { SettingsWindow::notify_history_changed(); });
    }

    if (result.ok) {
        std::wstring ans = widen(result.answer);
        ui_post([this, quoted, ans] { set_status(HudKind::Done, L"Done", quoted, ans, cfg_.auto_hide_seconds + 2); });
        if (cfg_.tts_enabled) speak(result.answer);
    } else if (result.error != "cancelled") {
        std::wstring err = widen(result.error);
        std::wstring head = result.rate_limited ? L"Rate limit reached - try again shortly" : L"Something went wrong";
        ui_post([this, quoted, err, head] { set_status(HudKind::Error, head, quoted, err, 9); });
    }
}

void App::open_settings(bool first_run) {
    SettingsWindow::open(inst_, cfg_, hw_, first_run, [this](const Config& c) {
        bool backend_changed = c.backend_override != cfg_.backend_override;
        cfg_ = c;
        apply_config();
        if (!cfg_.tts_enabled) player_.stop();
        if (running_from_install_dir()) install::set_autostart(cfg_.autostart);
        if (backend_changed) {
            set_status(HudKind::Info, L"Restarting to apply the speech engine change...", L"", L"", 2);
            relaunch();
        } else {
            set_status(HudKind::Info, L"Settings saved", L"", L"", 2);
        }
    });
}

void App::speak(const std::string& text) {
    if (!speech_.tts_ready() || quitting_) return;
    std::vector<float> audio;
    int rate = 0;
    if (speech_.synthesize(text, cfg_.tts_speaker, (float)cfg_.tts_speed, audio, rate)) player_.play(audio, rate);
}

// Worker thread: ask the user on the UI thread and block for the answer (denied on timeout).
bool App::confirm_action(const std::string& description) {
    auto answer = std::make_shared<std::promise<bool>>();
    auto fut = answer->get_future();
    ui_post([this, answer, description] {
        std::wstring what = widen(description);
        set_status(HudKind::Info, L"Waiting for your confirmation", L"", what);
        answer->set_value(show_confirm_dialog(inst_, what));
    });
    while (fut.wait_for(std::chrono::milliseconds(200)) != std::future_status::ready)
        if (quitting_) return false;
    return fut.get();
}

// ------------------------------------------------------------------------------------------ updates

bool App::idle() const {
    return !busy_ && !recorder_.recording() && !SettingsWindow::is_open() && !player_.playing();
}

void App::check_for_updates(bool manual, bool install_now) {
    if (update_busy_.exchange(true)) return;
    if (install::is_dev_build()) {
        update_busy_ = false;
        if (manual) set_status(HudKind::Info, L"Development build", L"", L"Auto-update is disabled for local builds.", 4);
        return;
    }
    if (manual) set_status(HudKind::Info, L"Checking for updates...");
    if (update_thread_.joinable()) update_thread_.join();
    update_thread_ = std::thread([this, manual, install_now] {
        updater::UpdateInfo info;
        std::string err;
        bool ok = updater::check_latest(VC_VERSION_STRING, cfg_.update_channel == "beta", &info, &err);
        if (!ok) {
            log("update check failed: %s", err.c_str());
            ui_post([this, manual, err] {
                update_busy_ = false;
                if (manual) set_status(HudKind::Error, L"Update check failed", L"", widen(err), 5);
            });
            return;
        }
        if (!info.available) {
            ui_post([this, manual] {
                update_busy_ = false;
                pending_ = {};
                if (manual) set_status(HudKind::Done, L"You're up to date", L"", L"VoiceController v" + widen(VC_VERSION_STRING), 3);
            });
            return;
        }
        log("update available: %s (current %s)", info.tag.c_str(), VC_VERSION_STRING);
        bool auto_install = install_now || cfg_.update_mode == "auto";
        if (!auto_install) {
            ui_post([this, info] {
                update_busy_ = false;
                pending_ = info;
                set_status(HudKind::Info, L"Update available: v" + widen(info.version), L"", L"Open the tray menu to install it.", 6);
            });
            return;
        }
        std::filesystem::path staged;
        bool dl = updater::download_verified(info, nullptr, &quitting_, &staged, &err);
        ui_post([this, info, dl, staged, err] {
            update_busy_ = false;
            if (!dl) {
                log("update download failed: %s", err.c_str());
                set_status(HudKind::Error, L"Update failed", L"", widen(err), 6);
                return;
            }
            pending_ = info;
            staged_ = staged;
            try_apply_pending_update();
        });
    });
}

void App::try_apply_pending_update() {
    if (staged_.empty()) { KillTimer(hwnd_, kTimerApplyUpdate); return; }
    if (!idle()) {  // never swap the exe in the middle of a command; try again in a minute
        SetTimer(hwnd_, kTimerApplyUpdate, 60 * 1000, nullptr);
        return;
    }
    KillTimer(hwnd_, kTimerApplyUpdate);
    std::string err;
    if (!updater::apply_staged(staged_, &err)) {
        log("applying update failed: %s", err.c_str());
        set_status(HudKind::Error, L"Update could not be installed", L"", widen(err), 6);
        std::error_code ec;
        std::filesystem::remove(staged_, ec);
        staged_.clear();
        return;
    }
    log("update to %s installed; restarting", pending_.tag.c_str());
    set_status(HudKind::Info, L"Updating to v" + widen(pending_.version) + L"...", L"", L"Restarting", 3);
    staged_.clear();
    std::wstring cmd = L"\"" + install_exe_path().wstring() + L"\" --post-update";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        DestroyWindow(hwnd_);
    }
}

// Auto mode only: measure each candidate backend once (in a child process, so a crashing GPU driver cannot take the
// app down and so each gets a clean runtime) and remember the results for this hardware + app version.
void App::run_benchmarks_if_needed(const std::vector<Backend>& chain) {
    if (cfg_.backend_override != "auto") return;
    bool has_gpu_candidate = false;
    for (Backend b : chain) if (b != Backend::Cpu && provision::pack_installed(b)) has_gpu_candidate = true;
    if (!has_gpu_candidate) return;

    std::string key = (hw_.best() ? hw_.best()->name : std::string("none")) + "|sherpa-" + provision::kSherpaVersion;  // speed depends on hardware + runtime, not the app version
    if (cfg_.bench_key == key && cfg_.bench_ms.count("cpu")) return;

    ui_post([this] { set_status(HudKind::Info, L"Optimizing for your hardware", L"", L"One-time speed test of the available speech engines..."); });
    cfg_.bench_ms.clear();
    cfg_.bench_key = key;
    std::vector<Backend> todo;
    for (Backend b : chain) if (b != Backend::Cpu && provision::pack_installed(b)) todo.push_back(b);
    todo.push_back(Backend::Cpu);
    for (Backend b : todo) {
        if (quitting_) return;
        auto r = tools::run_process_capture(L"\"" + exe_path().wstring() + L"\" --bench " + widen(backend_name(b)), 120000, 400);
        auto pos = r.output.find("BENCH_MS ");
        if (pos != std::string::npos) {
            double ms = atof(r.output.c_str() + pos + 9);
            cfg_.bench_ms[backend_name(b)] = ms;
            log("benchmark %s: %.0f ms", backend_name(b), ms);
        } else {
            log("benchmark %s failed (%s): %s", backend_name(b), r.timed_out ? "timeout" : "error", r.output.c_str());
            if (b != Backend::Cpu) cfg_.failed_backends.push_back(backend_name(b));
        }
    }
    cfg_.save();
}

}  // namespace vc
