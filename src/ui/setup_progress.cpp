#include "ui/setup_progress.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <thread>

#include "install/provision.h"
#include "ui/theme.h"
#include "util.h"

namespace vc {
namespace {
using namespace ui;

enum { ID_SKIP = 200, ID_QUIT, ID_RETRY };

struct Ctx {
    HINSTANCE inst;
    std::vector<Backend> chain;
    std::function<void(bool, std::vector<Backend>)> done;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    Canvas cv, bcv;
    std::atomic<bool> cancel{false}, skip{false};
    std::thread worker;
    bool completed_ok = false, failed = false;
    std::vector<Backend> unavailable;
    std::wstring status = L"Starting...";
    int permille = 0;
};
Ctx* g_ctx = nullptr;

void start_worker(Ctx* c);

void paint(Ctx* c) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(c->hwnd, &ps);
    RECT rc;
    GetClientRect(c->hwnd, &rc);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(mem, bmp);
    const Palette& p = palette();
    float s = c->cv.s();
    if (c->cv.begin(mem, rc)) {
        c->cv.clear(col(p.bg));
        float W = (float)rc.right;
        c->cv.text(L"Setting up VoiceController", D2D1::RectF(28 * s, 22 * s, W - 28 * s, 56 * s), Style::Title, col(p.text), Align::Left, true);
        c->cv.text(L"Downloading the local speech engine and voice models (about 1 GB, one time only). Everything runs on your PC; "
                   L"nothing you say is uploaded.",
                   D2D1::RectF(28 * s, 62 * s, W - 28 * s, 110 * s), Style::Subtitle, col(p.sub), Align::Left, false, true);
        D2D1_RECT_F track = D2D1::RectF(28 * s, 124 * s, W - 28 * s, 134 * s);
        c->cv.fill_round(track, 5, col(p.track));
        D2D1_RECT_F fill = track;
        fill.right = track.left + (track.right - track.left) * std::clamp(c->permille, 0, 1000) / 1000.f;
        if (fill.right - fill.left > 1) c->cv.fill_round(fill, 5, col(c->failed ? p.danger : p.accent));
        c->cv.text(c->status, D2D1::RectF(28 * s, 144 * s, W - 28 * s, 196 * s), Style::Body, col(c->failed ? p.danger : p.text), Align::Left, false, true);
        c->cv.end();
    }
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(c->hwnd, &ps);
}

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    Ctx* c = g_ctx;
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: if (c) { paint(c); return 0; } break;
    case WM_DRAWITEM:
        if (c) {
            auto* di = reinterpret_cast<DRAWITEMSTRUCT*>(l);
            BtnInfo info;
            info.kind = BtnKind::Secondary;
            info.text = di->CtlID == ID_SKIP ? L"Skip GPU runtime" : di->CtlID == ID_RETRY ? L"Retry" : L"Quit";
            if (di->CtlID == ID_RETRY) info.kind = BtnKind::Primary;
            info.surface = palette().bg;
            draw_button(c->bcv, *di, info);
            return TRUE;
        }
        break;
    case WM_COMMAND:
        if (!c) break;
        switch (LOWORD(w)) {
        case ID_SKIP:
            c->skip = true;
            EnableWindow(GetDlgItem(h, ID_SKIP), FALSE);
            return 0;
        case ID_QUIT:
        case IDCANCEL:
            c->cancel = true;
            c->skip = true;
            DestroyWindow(h);
            return 0;
        case ID_RETRY:
            ShowWindow(GetDlgItem(h, ID_RETRY), SW_HIDE);
            c->cancel = false;
            c->failed = false;
            if (c->worker.joinable()) c->worker.join();
            start_worker(c);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_SETTINGCHANGE:
        if (l && lstrcmpW((LPCWSTR)l, L"ImmersiveColorSet") == 0 && ui::mode() == "system") {
            apply_window_theme(h);
            RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
        return 0;
    case WM_CLOSE: if (c) { c->cancel = true; c->skip = true; } DestroyWindow(h); return 0;
    case WM_DESTROY: {
        if (!c) break;
        c->cancel = true;
        c->skip = true;
        if (c->worker.joinable()) c->worker.join();
        auto done = c->done;
        bool ok = c->completed_ok;
        auto un = c->unavailable;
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
                c->status = widen(what);
                if (f >= 0) c->permille = (int)(f * 1000);
                InvalidateRect(c->hwnd, nullptr, FALSE);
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
                c->failed = true;
                c->status = widen("Setup failed: " + r.error + "\nCheck your internet connection and try again.");
                ShowWindow(GetDlgItem(c->hwnd, ID_RETRY), SW_SHOW);
                InvalidateRect(c->hwnd, nullptr, FALSE);
            }
        });
    });
}

}  // namespace

void SetupProgress::run(HINSTANCE inst, std::vector<Backend> chain, std::function<void(bool, std::vector<Backend>)> done) {
    if (g_ctx) return;
    auto* c = new Ctx();
    c->inst = inst;
    c->chain = std::move(chain);
    c->done = std::move(done);
    g_ctx = c;

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"VoiceControllerSetup";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(100));
    RegisterClassExW(&wc);
    c->dpi = GetDpiForSystem();
    if (!c->cv.init(c->dpi / 96.f) || !c->bcv.init(c->dpi / 96.f)) { g_ctx = nullptr; delete c; return; }
    auto S = [&](int v) { return MulDiv(v, (int)c->dpi, 96); };

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    RECT rc{0, 0, S(560), S(270)};
    AdjustWindowRectExForDpi(&rc, style, FALSE, 0, c->dpi);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    c->hwnd = CreateWindowExW(0, wc.lpszClassName, L"VoiceController - first-time setup", style, (GetSystemMetrics(SM_CXSCREEN) - ww) / 2,
                              (GetSystemMetrics(SM_CYSCREEN) - wh) / 2, ww, wh, nullptr, nullptr, inst, nullptr);
    apply_window_theme(c->hwnd);
    auto mk = [&](int id, int x, int w) {
        HWND b = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, S(x), S(270 - 62), S(w), S(38), c->hwnd,
                                 (HMENU)(INT_PTR)id, inst, nullptr);
        enable_hover(b);
    };
    mk(ID_SKIP, 28, 160);
    mk(ID_RETRY, 560 - 28 - 110 - 10 - 100, 110);
    mk(ID_QUIT, 560 - 28 - 100, 100);
    ShowWindow(GetDlgItem(c->hwnd, ID_RETRY), SW_HIDE);
    bool has_gpu = false;
    for (Backend be : c->chain) if (be != Backend::Cpu) has_gpu = true;
    if (!has_gpu) ShowWindow(GetDlgItem(c->hwnd, ID_SKIP), SW_HIDE);
    ShowWindow(c->hwnd, SW_SHOW);
    SetForegroundWindow(c->hwnd);
    start_worker(c);
}

}  // namespace vc
