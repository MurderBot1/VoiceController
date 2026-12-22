// Developer helper: `VoiceController.exe --show-settings [light|dark|system] [skills]` opens the settings window on its own.
#include <windows.h>

#include <functional>
#include <memory>
#include <string>

#include <ctime>
#include <filesystem>

#include "agent/history.h"
#include "app/config.h"
#include "hw/gpu_detect.h"
#include "ui/settings.h"
#include "tools/mcp.h"
#include "tools/plugins.h"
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
    bool tools_view = false, first_run = false, skills_page = false, conv_page = false, demo = false;
    for (int i = 2; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"light" || a == L"dark" || a == L"system") cfg.theme = narrow(a);
        if (a == L"first") first_run = true;
        if (a == L"skills") skills_page = true;
        if (a == L"tools") { skills_page = true; tools_view = true; }
        if (a == L"conversations") conv_page = true;
        if (a == L"demo") demo = true;
    }
    if (demo) {
        if (tools_view) {  // a sample plugin tool in a temp folder so the Tools view shows one
            auto td = std::filesystem::temp_directory_path() / "vc_demo_tools";
            std::error_code ec;
            std::filesystem::remove_all(td, ec);
            std::filesystem::create_directories(td, ec);
            plugins::set_tools_dir_for_tests(td);
            write_text_file(td / "host_name.json", R"({"name":"host_name","description":"Report this computer's host name.","parameters":{"type":"object","properties":{"style":{"type":"string","description":"short or full"}},"required":[]},"tier":"confirm","run":{"type":"command","command":{"windows":["hostname"],"macos":["hostname"],"linux":["hostname"]},"timeout_ms":5000}})");
        }  // sample conversations in a temp file so the real history is untouched
        history::set_storage_path_for_tests(std::filesystem::temp_directory_path() / L"vc_demo_history.json");
        history::clear();
        long long now = (long long)std::time(nullptr);
        history::add({now - 40, "Turn the volume down to thirty percent", "Volume set to 30 percent.", "", {{"set_volume(level=30)", "Volume is 30%"}}, 2400, "ollama", "qwen3.5:9b"});
        history::add({now - 3600, "Open notepad and type hello world", "Opened Notepad and typed it.", "", {{"open_app(name='notepad')", "Opened notepad"}, {"type_text(text='hello world')", "Typed 11 characters"}}, 6100, "ollama", "qwen3.5:9b"});
        history::add({now - 90000, "Search google for weather in Seattle", "", "Can't reach Ollama at http://localhost:11434", {}, 800, "ollama", "qwen3.5:9b"});
    }
    tools::Registry mcp_registry;  // Tools view: connect the servers in mcp.json, as the app would
    mcp::Manager servers(mcp_registry);
    if (tools_view) {
        servers.reload();
        servers.wait_settled(15000);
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
        if (sw && tools_view) SendMessageW(sw, WM_COMMAND, MAKEWPARAM(99, BN_CLICKED), (LPARAM)GetDlgItem(sw, 99));
        if (sw && tools_view && demo) {  // scroll to the end of the list and select the last row (the plugin tool)
            for (int i = 0; i < 40; ++i) SendMessageW(sw, WM_MOUSEWHEEL, MAKEWPARAM(0, (short)-120), 0);
            for (int row = 5; row >= 0; --row) if (GetDlgItem(sw, 300 + row)) { SendMessageW(sw, WM_COMMAND, MAKEWPARAM(300 + row, BN_CLICKED), (LPARAM)GetDlgItem(sw, 300 + row)); break; }
        }
    }
    if (conv_page) {
        HWND sw = SettingsWindow::handle();
        if (sw) SendMessageW(sw, WM_COMMAND, MAKEWPARAM(98, BN_CLICKED), (LPARAM)GetDlgItem(sw, 98));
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

// Developer helper: `--show-hud` shows several demo conversation cards so clicking (select / dismiss) can be tried.
#include "ui/overlay.h"

namespace vc {
int run_show_hud(int argc, wchar_t** argv) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = host_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"VCHudHost";
    RegisterClassW(&wc);
    HWND host = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
    set_ui_window(host);
    Config cfg = Config::load();
    for (int i = 2; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"light" || a == L"dark") cfg.theme = narrow(a);
    }
    ui::set_mode(cfg.theme);
    Overlay ov;
    ov.create(inst);
    ov.configure(cfg.corner, cfg.opacity, cfg.hud_monitor);
    ov.set_handlers([&ov](int id) { ov.remove_card(id); }, [&ov](int id) { ov.set_selected(ov.selected() == id ? 0 : id); });
    ov.show_card(1, HudKind::Done, L"Done", L"“Turn the volume down to thirty percent”", L"Volume set to 30 percent.");
    ov.show_card(2, HudKind::Done, L"Done", L"“Open notepad and type hello world”", L"Opened Notepad and typed it.", Overlay::kHourMs, 3);
    ov.show_card(3, HudKind::Error, L"Something went wrong", L"“Search google for weather in Seattle”", L"Can't reach Ollama at http://localhost:11434");
    ov.show_card(4, HudKind::Thinking, L"Thinking...", L"“What's using all my memory?”");
    for (int i = 5; i <= 9; ++i)  // more than the 6 visible cards: exercises the "older conversations hidden" path
        ov.show_card(i, HudKind::Done, L"Done", L"“Extra conversation " + std::to_wstring(i) + L"”", L"Answer " + std::to_wstring(i));
    ov.set_selected(2);
    ULONGLONG end = GetTickCount64() + 25000;
    MSG m;
    while (GetTickCount64() < end) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(10);
    }
    return 0;
}
}  // namespace vc
