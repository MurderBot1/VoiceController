#include "ui/confirm.h"

#include <algorithm>

namespace vc {
namespace {

struct State {
    bool done = false;
    bool allowed = false;
    HFONT font = nullptr, bold = nullptr;
    std::wstring text;
};

constexpr int ID_ALLOW = 1, ID_DENY = 2;
constexpr UINT_PTR kTimeout = 7;

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* st = reinterpret_cast<State*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
    case WM_NCCREATE:
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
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
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassExW(&wc);
        registered = true;
    }
    State st;
    st.text = what;
    UINT dpi = GetDpiForSystem();
    auto S = [&](int v) { return MulDiv(v, (int)dpi, 96); };
    NONCLIENTMETRICSW ncm{sizeof(ncm)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
    st.font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW b = ncm.lfMessageFont;
    b.lfWeight = FW_SEMIBOLD;
    st.bold = CreateFontIndirectW(&b);

    int W = 420, H = 190;
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int ww = S(W), wh = S(H);
    HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"VoiceControllerConfirm", L"VoiceController - confirm action",
                             WS_POPUP | WS_CAPTION | WS_SYSMENU, wa.right - ww - S(16), wa.bottom - wh - S(16), ww, wh, nullptr, nullptr,
                             inst, &st);
    if (!h) { DeleteObject(st.font); DeleteObject(st.bold); return false; }
    auto mk = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, int x, int y, int w, int hgt, int id, HFONT f) {
        HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(hgt), h, (HMENU)(INT_PTR)id, inst, nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
        return c;
    };
    RECT rc;
    GetClientRect(h, &rc);
    int cw = MulDiv(rc.right, 96, (int)dpi);
    mk(L"STATIC", L"VoiceController wants to:", SS_LEFT, 14, 12, cw - 28, 20, -1, st.bold);
    mk(L"STATIC", what.c_str(), SS_LEFT, 14, 38, cw - 28, 70, -1, st.font);
    mk(L"BUTTON", L"Allow", BS_PUSHBUTTON, cw - 14 - 100 - 8 - 100, 118, 100, 30, ID_ALLOW, st.font);
    mk(L"BUTTON", L"Deny", BS_DEFPUSHBUTTON, cw - 14 - 100, 118, 100, 30, ID_DENY, st.font);
    SetTimer(h, kTimeout, 30000, nullptr);
    ShowWindow(h, SW_SHOW);
    SetForegroundWindow(h);

    MSG msg;
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(h, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (IsWindow(h)) DestroyWindow(h);
    DeleteObject(st.font);
    DeleteObject(st.bold);
    return st.allowed;
}

}  // namespace vc
