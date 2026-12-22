// The recorder's own windows: the "REC" indicator with its Stop button, and the drag-to-select region overlay.
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <thread>

#include "tools/capture_win.h"
#include "tools/win_util.h"

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace vc::capture {
namespace {

struct DpiScope {
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ~DpiScope() { if (old) SetThreadDpiAwarenessContext(old); }
};

constexpr wchar_t kIndicatorClass[] = L"VoiceControllerRecording";
constexpr wchar_t kSelectClass[] = L"VoiceControllerSelect";

void register_class(const wchar_t* name, WNDPROC proc, HCURSOR cursor) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = name;
    wc.hCursor = cursor;
    RegisterClassExW(&wc);  // fails harmlessly when already registered
}

template <class T>
T* self_of(HWND h, UINT m, LPARAM l) {
    if (m == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    return reinterpret_cast<T*>(GetWindowLongPtrW(h, GWLP_USERDATA));
}

HFONT font(int px, int weight) {
    return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

}  // namespace

// ---------------------------------------------------------------------------------------------------- indicator

struct Indicator::Impl {
    HMONITOR monitor;
    std::function<void()> on_stop;
    std::thread thread;
    HWND hwnd = nullptr;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ULONGLONG since = GetTickCount64();
    float scale = 1.f;
    RECT button{};
    bool stopping = false;

    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        Impl* me = self_of<Impl>(h, m, l);
        if (!me) return DefWindowProcW(h, m, w, l);
        switch (m) {
        case WM_TIMER:
            SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_PAINT: me->paint(h); return 0;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_NCHITTEST: {  // everything but the button drags the indicator out of the way
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(h, &p);
            return PtInRect(&me->button, p) ? HTCLIENT : HTCAPTION;
        }
        case WM_LBUTTONUP: {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (PtInRect(&me->button, p) && !me->stopping) {
                me->stopping = true;
                InvalidateRect(h, nullptr, FALSE);
                me->on_stop();
            }
            return 0;
        }
        case WM_CLOSE: DestroyWindow(h); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }

    void paint(HWND h) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        HBRUSH bg = CreateSolidBrush(RGB(28, 30, 36)), red = CreateSolidBrush(RGB(239, 77, 84)),
               gray = CreateSolidBrush(RGB(70, 74, 86));
        FillRect(dc, &r, bg);
        const int pad = (int)(14 * scale), dot = (int)(12 * scale), mid = r.bottom / 2;
        HGDIOBJ old_brush = SelectObject(dc, red), old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
        Ellipse(dc, pad, mid - dot / 2, pad + dot + 1, mid + dot / 2 + 1);
        HFONT f = font((int)(15 * scale), FW_SEMIBOLD);
        HGDIOBJ old_font = SelectObject(dc, f);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(240, 242, 248));
        const unsigned long long s = (GetTickCount64() - since) / 1000;
        wchar_t text[32];
        swprintf_s(text, L"REC  %llu:%02llu", s / 60, s % 60);
        RECT t{pad * 2 + dot, 0, button.left, r.bottom};
        DrawTextW(dc, text, -1, &t, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        FillRect(dc, &button, stopping ? gray : red);
        DrawTextW(dc, stopping ? L"Saving" : L"Stop", -1, &button, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        SelectObject(dc, old_font);
        SelectObject(dc, old_pen);
        SelectObject(dc, old_brush);
        DeleteObject(f);
        DeleteObject(bg);
        DeleteObject(red);
        DeleteObject(gray);
        EndPaint(h, &ps);
    }

    void run() {
        DpiScope dpi;
        register_class(kIndicatorClass, proc, LoadCursorW(nullptr, IDC_ARROW));
        MONITORINFO mi{sizeof(mi), {}, {}, 0};
        GetMonitorInfoW(monitor, &mi);
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, kIndicatorClass,
                               L"VoiceController recording", WS_POPUP, mi.rcWork.left, mi.rcWork.top, 10, 10, nullptr, nullptr,
                               GetModuleHandleW(nullptr), this);
        if (hwnd) {
            scale = GetDpiForWindow(hwnd) / 96.f;
            const int w = (int)(220 * scale), h = (int)(44 * scale);
            button = {w - (int)(84 * scale), (int)(8 * scale), w - (int)(8 * scale), h - (int)(8 * scale)};
            SetLayeredWindowAttributes(hwnd, 0, 240, LWA_ALPHA);
            SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
            SetWindowPos(hwnd, HWND_TOPMOST, (mi.rcWork.left + mi.rcWork.right - w) / 2, mi.rcWork.top + (int)(8 * scale), w, h,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
            SetTimer(hwnd, 1, 250, nullptr);
        }
        SetEvent(ready);
        MSG m;
        while (hwnd && GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
    }
};

Indicator::Indicator(HMONITOR monitor, std::function<void()> on_stop) : impl_(new Impl{monitor, std::move(on_stop)}) {
    impl_->thread = std::thread([p = impl_] { p->run(); });
    WaitForSingleObject(impl_->ready, 3000);
}

Indicator::~Indicator() {
    WaitForSingleObject(impl_->ready, INFINITE);
    if (impl_->hwnd) PostMessageW(impl_->hwnd, WM_CLOSE, 0, 0);
    impl_->thread.join();
    CloseHandle(impl_->ready);
    delete impl_;
}

HWND Indicator::hwnd() const { return impl_->hwnd; }

// ---------------------------------------------------------------------------------------------------- region

namespace {

constexpr COLORREF kHole = RGB(255, 0, 255);  // colour key: the selected rectangle shows the desktop undimmed

struct Selection {
    POINT origin{}, a{}, b{};
    bool dragging = false, done = false, ok = false;

    RECT rect() const {  // client coordinates
        return {std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
    }

    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        Selection* s = self_of<Selection>(h, m, l);
        if (!s) return DefWindowProcW(h, m, w, l);
        switch (m) {
        case WM_LBUTTONDOWN:
            s->a = s->b = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            s->dragging = true;
            SetCapture(h);
            return 0;
        case WM_MOUSEMOVE:
            if (s->dragging) {
                s->b = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (s->dragging) {
                s->b = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                s->dragging = false;
                ReleaseCapture();
                const RECT r = s->rect();
                s->ok = r.right - r.left >= 8 && r.bottom - r.top >= 8;
                s->done = s->ok;  // a mere click: keep waiting for a drag
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_RBUTTONUP: s->done = true; s->ok = false; return 0;
        case WM_KEYDOWN:
            if (w == VK_ESCAPE) { s->done = true; s->ok = false; }
            return 0;
        case WM_CLOSE: s->done = true; s->ok = false; return 0;
        case WM_PAINT: s->paint(h); return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }

    void paint(HWND h) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT all;
        GetClientRect(h, &all);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, all.right, all.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        HBRUSH shade = CreateSolidBrush(RGB(0, 0, 0)), edge = CreateSolidBrush(RGB(255, 255, 255)), hole = CreateSolidBrush(kHole);
        FillRect(mem, &all, shade);
        if (dragging || ok) {
            RECT r = rect();
            FillRect(mem, &r, hole);
            InflateRect(&r, 2, 2);
            FrameRect(mem, &r, edge);
            InflateRect(&r, -1, -1);
            FrameRect(mem, &r, edge);
        }
        HFONT f = font(22, FW_SEMIBOLD);
        HGDIOBJ old_font = SelectObject(mem, f);
        SetBkMode(mem, TRANSPARENT);
        SetTextColor(mem, RGB(255, 255, 255));
        // On the primary monitor, whose top left corner is the screen origin.
        RECT hint{-origin.x, -origin.y + 24, -origin.x + GetSystemMetrics(SM_CXSCREEN), -origin.y + 70};
        DrawTextW(mem, L"Drag to select a region  -  Esc to cancel", -1, &hint, DT_SINGLELINE | DT_CENTER);
        BitBlt(dc, 0, 0, all.right, all.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old_font);
        SelectObject(mem, old);
        DeleteObject(f);
        DeleteObject(bmp);
        DeleteObject(shade);
        DeleteObject(edge);
        DeleteObject(hole);
        DeleteDC(mem);
        EndPaint(h, &ps);
    }
};

}  // namespace

bool select_region(const std::atomic<bool>* cancel, RECT& out) {
    static std::mutex one_at_a_time;
    std::unique_lock<std::mutex> lk(one_at_a_time, std::try_to_lock);
    if (!lk) return false;
    Selection s;
    std::thread([&] {
        DpiScope dpi;
        register_class(kSelectClass, Selection::proc, LoadCursorW(nullptr, IDC_CROSS));
        s.origin = {GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN)};
        HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED, kSelectClass, L"Select a region", WS_POPUP,
                                 s.origin.x, s.origin.y, GetSystemMetrics(SM_CXVIRTUALSCREEN),
                                 GetSystemMetrics(SM_CYVIRTUALSCREEN), nullptr, nullptr, GetModuleHandleW(nullptr), &s);
        if (!h) return;
        SetLayeredWindowAttributes(h, kHole, 110, LWA_ALPHA | LWA_COLORKEY);
        ShowWindow(h, SW_SHOW);
        tools::force_foreground(h);  // for Esc
        const ULONGLONG deadline = GetTickCount64() + 60'000;
        while (!s.done && GetTickCount64() < deadline && !(cancel && cancel->load())) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
            if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) break;  // also when the focus could not be taken
        }
        DestroyWindow(h);
    }).join();
    if (!s.done || !s.ok) return false;
    const RECT r = s.rect();
    out = {r.left + s.origin.x, r.top + s.origin.y, r.right + s.origin.x, r.bottom + s.origin.y};
    return true;
}

}  // namespace vc::capture
