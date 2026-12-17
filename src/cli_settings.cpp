// Developer helper: `VoiceController.exe --show-settings [light|dark|system] [skills]` opens the settings window on its own.
#include <windows.h>

#include <functional>
#include <memory>
#include <string>

#include "app/config.h"
#include "hw/gpu_detect.h"
#include "ui/settings.h"
#include "ui/theme.h"
#include "util.h"

namespace vc {
namespace {
LRESULT CALLBACK host_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_VC_RUN) {
        std::unique_ptr<std::function<void()>> fn(reinterpret_cast<std::function<void()>*>(l));
        if (fn && *fn) (*fn)();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
}  // namespace

int run_show_settings(int argc, wchar_t** argv) {
    Config cfg = Config::load();
    bool first_run = false, skills_page = false;
    for (int i = 2; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"light" || a == L"dark" || a == L"system") cfg.theme = narrow(a);
        if (a == L"first") first_run = true;
        if (a == L"skills") skills_page = true;
    }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = host_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"VCSettingsHost";
    RegisterClassW(&wc);
    HWND host = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
    set_ui_window(host);
    ui::set_mode(cfg.theme);
    SettingsWindow::open(inst, cfg, detect_hardware(), first_run, nullptr);
    if (skills_page) {
        // Switch to the Skills tab by clicking it (control id 97).
        HWND sw = SettingsWindow::handle();
        if (sw) SendMessageW(sw, WM_COMMAND, MAKEWPARAM(97, BN_CLICKED), (LPARAM)GetDlgItem(sw, 97));
    }
    MSG m;
    while (SettingsWindow::is_open() && GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (HWND sw = SettingsWindow::handle(); sw && IsDialogMessageW(sw, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}

}  // namespace vc
