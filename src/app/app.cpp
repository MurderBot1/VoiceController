#include "app/app.h"
#include <objbase.h>
#include <shellapi.h>
#include <chrono>
#include <future>
#include <utility>
#include "core/services.h"
#include "install/installer.h"
#include "ui/confirm.h"
#include "tools/plugins.h"
#include "ui/settings.h"
#include "ui/setup_progress.h"
#include "ui/theme.h"
#include "util.h"
#include "version.h"

namespace vc {
namespace {
constexpr UINT kCmdQuit = 1001, kCmdOpenLogs = 1002, kCmdOpenFolder = 1003, kCmdToggleTts = 1004,
               kCmdSettings = 1005, kCmdCheckUpdate = 1006, kCmdInstallUpdate = 1007, kCmdRepair = 1008, kCmdPause = 1009;
constexpr UINT_PTR kTimerUpdateFirst = 101, kTimerUpdatePeriodic = 102, kTimerApplyUpdate = 103;
HudKind hud_kind(core::CardKind k) {
    switch (k) {
    case core::CardKind::Listening: return HudKind::Listening;
    case core::CardKind::Transcribing: return HudKind::Transcribing;
    case core::CardKind::Thinking: return HudKind::Thinking;
    case core::CardKind::Running: return HudKind::Running;
    case core::CardKind::Done: return HudKind::Done;
    case core::CardKind::Error: return HudKind::Error;
    case core::CardKind::Dictating: return HudKind::Dictating;
    default: return HudKind::Info;
    }
}
}  // namespace

App::App() = default;
App::~App() {
    quitting_ = true; if (assistant_) assistant_->shutdown();
    if (update_thread_.joinable()) update_thread_.join();
}

int App::run(HINSTANCE inst) {
    inst_ = inst; cfg_ = Config::load();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    post_update_ = std::wstring(GetCommandLineW()).find(L"--post-update") != std::wstring::npos;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = wnd_proc; wc.hInstance = inst; wc.lpszClassName = L"VoiceControllerMain";
    RegisterClassExW(&wc);
    hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"VoiceController", 0, 0, 0, 0, 0, nullptr, nullptr, inst, this);
    if (!hwnd_) return 1;
    set_ui_window(hwnd_);
    taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");
    if (!overlay_.create(inst)) log("overlay creation failed");
    overlay_.set_level_source([this] { return assistant_ ? assistant_->mic_level() : 0.f; });
    tray_.create(hwnd_, WM_VC_TRAY);
    show_tray_state();
    ui::set_mode(cfg_.theme);
    overlay_.configure(cfg_.corner, cfg_.opacity, cfg_.hud_monitor);
    log("VoiceController v%s started (%s)", VC_VERSION_STRING, install::is_dev_build() ? "dev build" : "installed");
    std::thread([] { install::cleanup_old_exe(); }).detach();
    install_services();
    assistant_ = std::make_unique<core::Assistant>(*this, cfg_);
    overlay_.set_handlers([this](int id) { if (assistant_) assistant_->dismiss(id); },
                          [this](int id) { if (assistant_) assistant_->select(id); });
    SettingsWindow::set_tools_changed_handler([this] {
        if (!assistant_) return;
        plugins::load_into(assistant_->registry());
        assistant_->reload_mcp();
    });
    assistant_->start();
    if (!install::is_dev_build() && cfg_.update_mode != "off") {
        SetTimer(hwnd_, kTimerUpdateFirst, 20 * 1000, nullptr);
        SetTimer(hwnd_, kTimerUpdatePeriodic, 6 * 60 * 60 * 1000, nullptr);
    }
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (HWND sw = SettingsWindow::handle(); sw && IsDialogMessageW(sw, &m)) continue;
        TranslateMessage(&m); DispatchMessageW(&m);
    }
    return 0;
}

void App::install_services() {
    auto& svc = core::services();
    svc.detect_hardware = [this] { hw_ = detect_hardware(); return hw_; };
    svc.host.relaunch = [this] { relaunch(); };
    svc.host.history_changed = [] { SettingsWindow::notify_history_changed(); };
    svc.host.hook_failed = [this] { tray_.set_icon(Tray::Icon::Error); };
    svc.host.launched_for_update = post_update_;
    svc.host.setup_progress = [this](const std::vector<Backend>& chain, std::function<void(bool, std::vector<Backend>)> done) {
        SetupProgress::run(inst_, chain, [this, done](bool ok, std::vector<Backend> un) {
            if (!ok) DestroyWindow(hwnd_);  // setup quit: shut down
            else done(true, std::move(un));
        });
    };
}

void App::apply_config() {
    ui::set_mode(cfg_.theme); overlay_.configure(cfg_.corner, cfg_.opacity, cfg_.hud_monitor);
    if (assistant_) assistant_->apply_config();
}

void App::open_settings(bool first_run) {
    SettingsWindow::open(inst_, cfg_, hw_, first_run, [this](const Config& c) {
        bool backend_changed = c.backend_override != cfg_.backend_override;
        const bool paused = cfg_.paused;  // the tray may have changed it while Settings was open
        cfg_ = c; cfg_.paused = paused;
        if (c.paused != paused) cfg_.save();
        apply_config();
        if (running_from_install_dir()) install::set_autostart(cfg_.autostart);
        toast(core::CardKind::Info, backend_changed ? "Restarting to apply the speech engine change..." : "Settings saved", "", 2);
        if (backend_changed) relaunch();
    }, assistant_ ? &assistant_->hotkeys() : nullptr);
}

void App::relaunch(const wchar_t* flag) {
    std::wstring cmd = L"\"" + exe_path().wstring() + L"\" " + flag;
    STARTUPINFOW si{sizeof(si)}; PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread); DestroyWindow(hwnd_);
    }
}

LRESULT CALLBACK App::wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto* a = reinterpret_cast<App*>(((CREATESTRUCTW*)l)->lpCreateParams);
        a->hwnd_ = h; SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)a);
    }
    auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    return self ? self->handle(m, w, l) : DefWindowProcW(h, m, w, l);
}

LRESULT App::handle(UINT m, WPARAM w, LPARAM l) {
    if (m == taskbar_created_ && m != 0) { tray_.re_add(); return 0; }
    switch (m) {
    case WM_VC_RUN: {
        std::unique_ptr<std::function<void()>> fn(reinterpret_cast<std::function<void()>*>(l));
        if (fn && *fn) (*fn)();
        return 0;
    }
    case WM_COPYDATA: {
        auto* cds = reinterpret_cast<COPYDATASTRUCT*>(l);
        if (!(install::is_dev_build() && cds && cds->dwData == 0x56434D53 && cds->lpData)) return FALSE;
        if (assistant_) assistant_->submit_text(std::string((const char*)cds->lpData, cds->cbData));
        return TRUE;
    }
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
        case kCmdPause:
            cfg_.paused = !cfg_.paused; cfg_.save();
            if (assistant_) assistant_->apply_config();
            show_tray_state();
            toast(core::CardKind::Info, cfg_.paused ? "Paused" : "Listening again", "", 2);
            break;
        case kCmdOpenFolder: ShellExecuteW(nullptr, L"open", app_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case kCmdToggleTts:
            cfg_.tts_enabled = !cfg_.tts_enabled; cfg_.save();
            if (!cfg_.tts_enabled && assistant_) assistant_->apply_config();
            break;
        case kCmdCheckUpdate: check_for_updates(true); break;
        case kCmdInstallUpdate: if (pending_.available) check_for_updates(true, true); break;
        case kCmdRepair:  // forget cached GPU failures and re-run provisioning with the progress window
            cfg_.failed_backends.clear(); cfg_.save();
            if (assistant_) assistant_->start();
            break;
        }
        return 0;
    case WM_ENDSESSION:  // signing out or shutting down: finish a running screen recording
        if (w && assistant_) assistant_->shutdown();
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

void App::show_tray_state() {
    tray_.set_icon(cfg_.paused ? Tray::Icon::Paused : Tray::Icon::Idle);
    const std::string state = cfg_.paused ? "paused" : backend_text_;
    tray_.set_tooltip(widen(state.empty() ? std::string("VoiceController") : "VoiceController - " + state));
}

void App::show_menu() {
    HMENU menu = CreatePopupMenu();
    auto add = [&](UINT flags, UINT id, const wchar_t* text) { AppendMenuW(menu, flags, id, text); };
    std::wstring title = L"VoiceController v" + widen(VC_VERSION_STRING);
    add(MF_STRING | MF_GRAYED, 0, title.c_str());
    if (!backend_text_.empty()) add(MF_STRING | MF_GRAYED, 0, widen(backend_text_).c_str());
    add(MF_SEPARATOR, 0, nullptr);
    if (pending_.available) add(MF_STRING, kCmdInstallUpdate, (L"Install update v" + widen(pending_.version) + L" and restart").c_str());
    add(MF_STRING | (cfg_.paused ? MF_CHECKED : 0), kCmdPause, L"Pause listening");
    add(MF_STRING, kCmdSettings, L"Settings...");
    add(MF_STRING | (cfg_.tts_enabled ? MF_CHECKED : 0), kCmdToggleTts, L"Voice feedback");
    add(MF_STRING, kCmdCheckUpdate, L"Check for updates"); add(MF_STRING, kCmdRepair, L"Repair downloads");
    add(MF_STRING, kCmdOpenFolder, L"Open data folder"); add(MF_STRING, kCmdOpenLogs, L"Open logs folder");
    add(MF_SEPARATOR, 0, nullptr); add(MF_STRING, kCmdQuit, L"Quit");
    POINT pt; GetCursorPos(&pt); SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0); DestroyMenu(menu);
}

// ------------------------------------------------------------------------------------------ core::Frontend
void App::show_card(const core::Card& card) {
    overlay_.show_card(card.id, hud_kind(card.kind), widen(card.status), widen(card.transcript), widen(card.detail),
                       card.sticky ? 0 : Overlay::kHourMs, card.messages);
}
void App::show_listening(const std::string& reply_hint) { overlay_.show(HudKind::Listening, L"Listening...", L"", widen(reply_hint)); }
void App::remove_card(int id) { overlay_.remove_card(id); } void App::hide_listening() { overlay_.remove_card(Overlay::kListenId); }
void App::show_dictating() { overlay_.show(HudKind::Dictating, L"Dictating...", L"", L"Release to type at the cursor"); }

void App::toast(core::CardKind kind, const std::string& title, const std::string& detail, double seconds) {
    overlay_.show(hud_kind(kind), widen(title), L"", widen(detail), seconds);
}
int App::selected_card() const { return overlay_.selected(); }
void App::clear_selection() { overlay_.set_selected(0); } void App::set_selected_card(int id) { overlay_.set_selected(id); }
void App::set_recording(bool recording) { tray_.set_icon(recording ? Tray::Icon::Active : cfg_.paused ? Tray::Icon::Paused : Tray::Icon::Idle); } void App::post(std::function<void()> fn) { ui_post(std::move(fn)); }
void App::speech_status(bool ready, const std::string& backend_text) {
    if (ready) { backend_text_ = backend_text; show_tray_state(); }
    else if (backend_text == "unavailable") {
        tray_.set_icon(Tray::Icon::Error); tray_.set_tooltip(L"VoiceController - speech unavailable");
    }
}
bool App::confirm(const std::string& description) {
    auto answer = std::make_shared<std::promise<bool>>();
    auto fut = answer->get_future();
    auto what = widen(description);
    post([this, answer, what] { answer->set_value(show_confirm_dialog(inst_, what)); });
    while (fut.wait_for(std::chrono::milliseconds(200)) != std::future_status::ready)
        if (quitting_) return false;
    return fut.get();
}

// ------------------------------------------------------------------------------------------ updates
bool App::idle() const { return assistant_ && assistant_->idle() && !SettingsWindow::is_open(); }

void App::check_for_updates(bool manual, bool install_now) {
    if (update_busy_.exchange(true)) return;
    if (install::is_dev_build()) {
        update_busy_ = false;
        if (manual) toast(core::CardKind::Info, "Development build", "Auto-update is disabled for local builds.", 4);
        return;
    }
    if (manual) toast(core::CardKind::Info, "Checking for updates...", "", 0);
    if (update_thread_.joinable()) update_thread_.join();
    update_thread_ = std::thread([this, manual, install_now] {
        updater::UpdateInfo info;
        std::string err;
        if (!updater::check_latest(VC_VERSION_STRING, cfg_.update_channel == "beta", &info, &err)) {
            log("update check failed: %s", err.c_str());
            post([this, manual, err] { update_busy_ = false; if (manual) toast(core::CardKind::Error, "Update check failed", err, 5); });
            return;
        }
        if (!info.available) {
            post([this, manual] {
                update_busy_ = false; pending_ = {};
                if (manual) toast(core::CardKind::Done, "You're up to date", "VoiceController v" + std::string(VC_VERSION_STRING), 3);
            });
            return;
        }
        log("update available: %s (current %s)", info.tag.c_str(), VC_VERSION_STRING);
        if (!(install_now || cfg_.update_mode == "auto")) {
            post([this, info] {
                update_busy_ = false; pending_ = info;
                toast(core::CardKind::Info, "Update available: v" + info.version, "Open the tray menu to install it.", 6);
            });
            return;
        }
        std::filesystem::path staged;
        bool dl = updater::download_verified(info, nullptr, &quitting_, &staged, &err);
        post([this, info, dl, staged, err] {
            update_busy_ = false;
            if (!dl) { log("update download failed: %s", err.c_str()); toast(core::CardKind::Error, "Update failed", err, 6); return; }
            pending_ = info; staged_ = staged; try_apply_pending_update();
        });
    });
}

void App::try_apply_pending_update() {
    if (staged_.empty()) { KillTimer(hwnd_, kTimerApplyUpdate); return; }
    if (!idle()) { SetTimer(hwnd_, kTimerApplyUpdate, 60 * 1000, nullptr); return; }  // busy: retry in a minute
    KillTimer(hwnd_, kTimerApplyUpdate);
    std::string err;
    if (!updater::apply_staged(staged_, &err)) {
        log("applying update failed: %s", err.c_str());
        toast(core::CardKind::Error, "Update could not be installed", err, 6);
        std::error_code ec; std::filesystem::remove(staged_, ec); staged_.clear();
        return;
    }
    log("update to %s installed; restarting", pending_.tag.c_str());
    toast(core::CardKind::Info, "Updating to v" + pending_.version + "...", "Restarting", 3);
    staged_.clear();
    std::wstring cmd = L"\"" + install_exe_path().wstring() + L"\" --post-update";
    STARTUPINFOW si{sizeof(si)}; PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread); DestroyWindow(hwnd_);
    }
}

}  // namespace vc
