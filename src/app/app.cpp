#include "app/app.h"

#include <objbase.h>
#include <shellapi.h>

#include "input/mouse_hook.h"
#include "util.h"
#include "version.h"

namespace vc {
namespace {
constexpr UINT kCmdQuit = 1001;
constexpr UINT kCmdOpenLogs = 1002;
constexpr UINT kCmdOpenFolder = 1003;
}  // namespace

App::App() = default;
App::~App() = default;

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
        overlay_.show(HudKind::Error, L"Mouse hook failed", L"", L"Push-to-talk is unavailable.", 6);
        tray_.set_icon(Tray::Icon::Error);
    } else {
        overlay_.show(HudKind::Info, L"VoiceController is running",
                      L"", L"Hold the mouse side button and speak.", 3);
    }
    log("VoiceController v%s started", VC_VERSION_STRING);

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
        case kCmdOpenFolder: ShellExecuteW(nullptr, L"open", app_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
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
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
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
        if (recorder_.recording() || busy_) return;
        std::string err;
        if (!recorder_.start(&err)) {
            overlay_.show(HudKind::Error, L"Microphone error", L"", widen(err), 6);
            return;
        }
        press_tick_ = GetTickCount64();
        press_button_ = button;
        tray_.set_icon(Tray::Icon::Active);
        overlay_.show(HudKind::Listening, L"Listening...");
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
    double secs = samples.size() / (double)Recorder::kSampleRate;
    auto wav = app_dir() / L"last_clip.wav";
    write_wav16(wav.wstring(), samples, Recorder::kSampleRate);
    wchar_t msg[160];
    swprintf(msg, ARRAYSIZE(msg), L"Captured %.1f s of audio", secs);
    overlay_.show(HudKind::Done, L"Recording captured", L"", msg, cfg_.auto_hide_seconds);
}

}  // namespace vc
