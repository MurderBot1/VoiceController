#include "ui/setup_progress.h"

#include <commctrl.h>

#include <atomic>
#include <memory>
#include <thread>

#include "install/provision.h"
#include "util.h"

namespace vc {
namespace {

enum { ID_BAR = 200, ID_STATUS, ID_SKIP, ID_QUIT, ID_RETRY, ID_TITLE };

struct Ctx {
    HINSTANCE inst;
    std::vector<Backend> chain;
    std::function<void(bool, std::vector<Backend>)> done;
    HWND hwnd = nullptr;
    HFONT font = nullptr, bold = nullptr;
    UINT dpi = 96;
    std::atomic<bool> cancel{false}, skip{false}, finished{false};
    std::thread worker;
    bool completed_ok = false;
    std::vector<Backend> unavailable;
};
Ctx* g_ctx = nullptr;

void start_worker(Ctx* c);

void set_status(Ctx* c, const std::string& s) { SetWindowTextW(GetDlgItem(c->hwnd, ID_STATUS), widen(s).c_str()); }

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    Ctx* c = g_ctx;
    switch (m) {
    case WM_COMMAND:
        if (!c) break;
        switch (LOWORD(w)) {
        case ID_SKIP:
            c->skip = true;
            EnableWindow(GetDlgItem(h, ID_SKIP), FALSE);
            return 0;
        case ID_QUIT:
            c->cancel = true;
            c->skip = true;
            DestroyWindow(h);
            return 0;
        case ID_RETRY:
            ShowWindow(GetDlgItem(h, ID_RETRY), SW_HIDE);
            c->cancel = false;
            if (c->worker.joinable()) c->worker.join();
            start_worker(c);
            return 0;
        }
        break;
    case WM_CLOSE: if (c) { c->cancel = true; c->skip = true; } DestroyWindow(h); return 0;
    case WM_DESTROY: {
        if (!c) break;
        c->cancel = true;
        c->skip = true;
        if (c->worker.joinable()) c->worker.join();
        auto done = c->done;
        bool ok = c->completed_ok;
        auto un = c->unavailable;
        DeleteObject(c->font);
        DeleteObject(c->bold);
        delete c;
        g_ctx = nullptr;
        if (done) ui_post([done, ok, un] { done(ok, un); });
        return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

void start_worker(Ctx* c) {
    c->worker = std::thread([c] {
        auto last = GetTickCount64();
        auto progress = [c, &last](const std::string& what, double f) {
            ULONGLONG now = GetTickCount64();
            if (f >= 0 && f < 1.0 && now - last < 100) return;
            last = now;
            ui_post([what, f, c] {
                if (g_ctx != c) return;
                set_status(c, what);
                if (f >= 0) SendMessageW(GetDlgItem(c->hwnd, ID_BAR), PBM_SETPOS, (WPARAM)(f * 1000), 0);
            });
        };
        auto r = provision::ensure_all(c->chain, progress, &c->cancel, &c->skip);
        ui_post([c, r] {
            if (g_ctx != c) return;
            if (r.ok) {
                c->completed_ok = true;
                c->unavailable = r.unavailable;
                DestroyWindow(c->hwnd);
            } else if (r.error != "cancelled") {
                set_status(c, "Setup failed: " + r.error + "\nCheck your internet connection and try again.");
                ShowWindow(GetDlgItem(c->hwnd, ID_RETRY), SW_SHOW);
            }
        });
    });
}

}  // namespace

void SetupProgress::run(HINSTANCE inst, std::vector<Backend> chain, std::function<void(bool, std::vector<Backend>)> done) {
    if (g_ctx) return;
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    auto* c = new Ctx();
    c->inst = inst;
    c->chain = std::move(chain);
    c->done = std::move(done);
    g_ctx = c;

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"VoiceControllerSetup";
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    c->dpi = GetDpiForSystem();
    auto S = [&](int v) { return MulDiv(v, (int)c->dpi, 96); };
    NONCLIENTMETRICSW ncm{sizeof(ncm)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, c->dpi);
    c->font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW b = ncm.lfMessageFont;
    b.lfWeight = FW_SEMIBOLD;
    b.lfHeight = b.lfHeight * 5 / 4;
    c->bold = CreateFontIndirectW(&b);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    RECT rc{0, 0, S(520), S(210)};
    AdjustWindowRectExForDpi(&rc, style, FALSE, 0, c->dpi);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    c->hwnd = CreateWindowExW(0, wc.lpszClassName, L"VoiceController - First-time setup", style,
                              (GetSystemMetrics(SM_CXSCREEN) - ww) / 2, (GetSystemMetrics(SM_CYSCREEN) - wh) / 2, ww, wh, nullptr, nullptr,
                              inst, nullptr);
    auto mk = [&](const wchar_t* cls, const wchar_t* txt, DWORD st, int x, int y, int w, int h, int id, HFONT f) {
        HWND ch = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | st, S(x), S(y), S(w), S(h), c->hwnd, (HMENU)(INT_PTR)id, inst, nullptr);
        SendMessageW(ch, WM_SETFONT, (WPARAM)f, TRUE);
        return ch;
    };
    mk(L"STATIC", L"Setting up VoiceController", SS_LEFT, 20, 16, 480, 28, ID_TITLE, c->bold);
    mk(L"STATIC", L"Downloading the local speech engine and voice models (about 1 GB, one time only). "
                  L"Everything runs on your PC; nothing you say is uploaded.",
       SS_LEFT, 20, 50, 480, 36, -1, c->font);
    HWND bar = mk(PROGRESS_CLASSW, L"", PBS_SMOOTH, 20, 96, 480, 18, ID_BAR, c->font);
    SendMessageW(bar, PBM_SETRANGE32, 0, 1000);
    mk(L"STATIC", L"Starting...", SS_LEFT | SS_ENDELLIPSIS, 20, 122, 480, 36, ID_STATUS, c->font);
    mk(L"BUTTON", L"Skip GPU runtime", BS_PUSHBUTTON, 20, 166, 140, 28, ID_SKIP, c->font);
    mk(L"BUTTON", L"Retry", BS_PUSHBUTTON, 300, 166, 100, 28, ID_RETRY, c->font);
    mk(L"BUTTON", L"Quit", BS_PUSHBUTTON, 410, 166, 90, 28, ID_QUIT, c->font);
    ShowWindow(GetDlgItem(c->hwnd, ID_RETRY), SW_HIDE);
    bool has_gpu = false;
    for (Backend be : c->chain) if (be != Backend::Cpu) has_gpu = true;
    if (!has_gpu) ShowWindow(GetDlgItem(c->hwnd, ID_SKIP), SW_HIDE);
    ShowWindow(c->hwnd, SW_SHOW);
    SetForegroundWindow(c->hwnd);
    start_worker(c);
}

}  // namespace vc
