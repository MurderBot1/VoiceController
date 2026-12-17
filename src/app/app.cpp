#include "app/app.h"

#include <objbase.h>

#include <chrono>
#include <future>
#include <shellapi.h>

#include "hw/backend_select.h"
#include "agent/types.h"
#include "app/secrets.h"
#include "input/mouse_hook.h"
#include "install/provision.h"
#include "ui/confirm.h"
#include "ui/settings.h"
#include "util.h"
#include "version.h"

namespace vc {
namespace {
constexpr UINT kCmdQuit = 1001;
constexpr UINT kCmdOpenLogs = 1002;
constexpr UINT kCmdOpenFolder = 1003;
constexpr UINT kCmdToggleTts = 1004;
constexpr UINT kCmdSettings = 1005;
}  // namespace

App::App() = default;

App::~App() {
    quitting_ = true;
    player_.stop();
    if (init_thread_.joinable()) init_thread_.join();
    if (worker_.joinable()) worker_.join();
}

int App::run(HINSTANCE inst) {
    inst_ = inst;
    cfg_ = Config::load();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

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

    if (!mouse_hook::start(hwnd_, WM_VC_PTT)) {
        set_status(HudKind::Error, L"Mouse hook failed", L"", L"Push-to-talk is unavailable.", 6);
        tray_.set_icon(Tray::Icon::Error);
    } else {
        set_status(HudKind::Info, L"VoiceController is running", L"", L"Loading speech models...", 3);
    }
    log("VoiceController v%s started", VC_VERSION_STRING);
    agent_ = std::make_unique<agent::Agent>(cfg_.max_tool_steps, registry_);
    tools::register_builtin_tools(registry_);
    init_speech_async();

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    mouse_hook::stop();
    return 0;
}

void App::apply_config() {
    mouse_hook::configure(cfg_.ptt_button, cfg_.suppress_default_action);
    overlay_.configure(cfg_.corner, cfg_.opacity);
}

void App::set_status(HudKind kind, const std::wstring& status, const std::wstring& transcript,
                     const std::wstring& detail, double autohide) {
    overlay_.show(kind, status, transcript, detail, autohide);
}

void App::init_speech_async() {
    init_thread_ = std::thread([this] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        hw_ = detect_hardware();
        log("hardware: %s", describe_hardware(hw_).c_str());

        // A crash while a GPU backend was initialising leaves a marker: treat that backend as failed.
        if (!cfg_.backend_attempt.empty()) {
            log("previous launch died while starting backend '%s'; marking it failed", cfg_.backend_attempt.c_str());
            cfg_.failed_backends.push_back(cfg_.backend_attempt);
            cfg_.backend_attempt.clear();
            cfg_.save();
        }
        auto chain = plan_backends(hw_, cfg_);
        Backend first = chain.front();
        for (Backend b : chain)
            if (provision::pack_installed(b)) { first = b; break; }
        if (first != Backend::Cpu) { cfg_.backend_attempt = backend_name(first); cfg_.save(); }

        auto r = speech_.init(chain, cfg_.tts_enabled);

        if (!r.newly_failed.empty()) {
            for (Backend b : r.newly_failed) cfg_.failed_backends.push_back(backend_name(b));
        }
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
                bool missing = !provision::stt_installed();
                set_status(HudKind::Error, missing ? L"Speech models not installed" : L"Speech engine failed",
                           L"", widen(r.error), 8);
                tray_.set_icon(Tray::Icon::Error);
                tray_.set_tooltip(L"VoiceController - speech unavailable");
                return;
            }
            speech_ready_ = true;
            std::string gpu = hw_.best() ? hw_.best()->name : "";
            backend_text_ = std::string("Parakeet STT on ") + backend_label(r.backend);
            if (r.backend != Backend::Cpu && !gpu.empty()) backend_text_ += " (" + gpu + ")";
            tray_.set_tooltip(widen("VoiceController - " + backend_text_));
            set_status(HudKind::Info, L"Ready", L"", widen(backend_text_), 3);
            if (!cfg_.setup_completed) open_settings(true);
        });
    });
}

void App::relaunch() {
    std::wstring cmd = L"\"" + exe_path().wstring() + L"\" --restarted";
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
    AppendMenuW(menu, MF_STRING, kCmdSettings, L"Settings...");
    AppendMenuW(menu, MF_STRING | (cfg_.tts_enabled ? MF_CHECKED : 0), kCmdToggleTts, L"Voice feedback");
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

    agent::RunHooks hooks;
    hooks.cancel = &cancel_;
    hooks.on_tool = [this, quoted](const std::string&, const std::string& summary) {
        ui_post([this, quoted, summary] { set_status(HudKind::Running, L"Running", quoted, widen(summary)); });
    };
    hooks.confirm = [this](const std::string& what) { return confirm_action(what); };

    agent_->set_max_steps(cfg_.max_tool_steps);
    auto result = agent_->run(*provider, text, fg_, hooks);

    if (!result.ok && result.rate_limited && cfg_.fallback_to_local && cfg_.provider != "ollama") {
        log("rate limited by %s; falling back to local Ollama (%s)", cfg_.provider.c_str(), cfg_.local_model.c_str());
        ui_post([this, quoted] { set_status(HudKind::Thinking, L"Rate limited - using local model...", quoted); });
        auto local = agent::make_provider("ollama", cfg_.local_base_url, cfg_.local_model, "");
        result = agent_->run(*local, text, fg_, hooks);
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

}  // namespace vc
