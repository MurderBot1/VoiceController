#include "ui/confirm.h"

#include <algorithm>

#include "ui/theme.h"

namespace vc {
namespace {
using namespace ui;

struct State {
    bool done = false;
    bool allowed = false;
    std::wstring text;
    Canvas cv, bcv;
    RECT text_rc{};
    UINT dpi = 96;
};

constexpr int ID_ALLOW = 1, ID_DENY = 2;
constexpr UINT_PTR kTimeout = 7;

void paint(HWND h, State* st) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(mem, bmp);
    const Palette& p = palette();
    float s = st->cv.s();
    if (st->cv.begin(mem, rc)) {
        st->cv.clear(col(p.bg));
        st->cv.fill_ellipse(26 * s, 30 * s, 5 * s, 5 * s, col(p.accent));
        st->cv.text(L"VoiceController wants to:", D2D1::RectF(42 * s, 16 * s, (float)rc.right - 16 * s, 44 * s), Style::Bold, col(p.text), Align::Left, true);
        D2D1_RECT_F card = D2D1::RectF(16 * s, 54 * s, (float)rc.right - 16 * s, (float)rc.bottom - 66 * s);
        st->cv.fill_round(card, 10, col(p.card));
        st->cv.stroke_round(card, 10, col(p.border));
        st->cv.text(st->text, D2D1::RectF(card.left + 14 * s, card.top + 10 * s, card.right - 14 * s, card.bottom - 8 * s), Style::Body, col(p.text),
                    Align::Left, false, true);
        st->cv.end();
    }
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(h, &ps);
}

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* st = reinterpret_cast<State*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
    case WM_NCCREATE:
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:
        if (st) { paint(h, st); return 0; }
        break;
    case WM_DRAWITEM:
        if (st) {
            auto* di = reinterpret_cast<DRAWITEMSTRUCT*>(l);
            BtnInfo info;
            info.kind = di->CtlID == ID_DENY ? BtnKind::Primary : BtnKind::Secondary;
            info.text = di->CtlID == ID_DENY ? L"Deny" : L"Allow";
            info.surface = palette().bg;
            draw_button(st->bcv, *di, info);
            return TRUE;
        }
        break;
    case WM_COMMAND:
        if (st && (LOWORD(w) == ID_ALLOW || LOWORD(w) == ID_DENY || LOWORD(w) == IDCANCEL)) {
            st->allowed = LOWORD(w) == ID_ALLOW;
            st->done = true;
            DestroyWindow(h);
        }
        return 0;
    case WM_TIMER:
        if (w == kTimeout && st) { st->done = true; DestroyWindow(h); }
        return 0;
    case WM_CLOSE:
        if (st) st->done = true;
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        if (st) st->done = true;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

}  // namespace

bool show_confirm_dialog(HINSTANCE inst, const std::wstring& what) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = proc;
        wc.hInstance = inst;
        wc.lpszClassName = L"VoiceControllerConfirm";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(100));
        RegisterClassExW(&wc);
        registered = true;
    }
    State st;
    st.text = what;
    st.dpi = GetDpiForSystem();
    if (!st.cv.init(st.dpi / 96.f) || !st.bcv.init(st.dpi / 96.f)) return false;
    auto S = [&](int v) { return MulDiv(v, (int)st.dpi, 96); };

    int W = 440, H = 220;
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    RECT rc{0, 0, S(W), S(H)};
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectExForDpi(&rc, style, FALSE, WS_EX_TOPMOST | WS_EX_TOOLWINDOW, st.dpi);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"VoiceControllerConfirm", L"VoiceController - confirm action", style,
                             wa.right - ww - S(16), wa.bottom - wh - S(16), ww, wh, nullptr, nullptr, inst, &st);
    if (!h) return false;
    apply_window_theme(h);
    auto btn = [&](const wchar_t* t, int id, int x) {
        HWND b = CreateWindowExW(0, L"BUTTON", t, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, S(x), S(H - 54), S(110), S(38), h,
                                 (HMENU)(INT_PTR)id, inst, nullptr);
        enable_hover(b);
    };
    btn(L"Allow", ID_ALLOW, W - 16 - 110 - 10 - 110);
    btn(L"Deny", ID_DENY, W - 16 - 110);
    SetTimer(h, kTimeout, 30000, nullptr);
    ShowWindow(h, SW_SHOW);
    SetForegroundWindow(h);
    SetFocus(GetDlgItem(h, ID_DENY));

    MSG msg;
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(h, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (IsWindow(h)) DestroyWindow(h);
    return st.allowed;
}

}  // namespace vc
