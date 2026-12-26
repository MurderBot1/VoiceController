#include "ui/tray.h"

#include <cmath>
#include <cstdint>

namespace vc {

// Draws a small microphone glyph on a coloured disc, so we need no .ico resource.
HICON Tray::make_icon(Icon i) {
    const int S = 32;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), S, -S, 1, 32, BI_RGB};
    HDC dc = GetDC(nullptr);
    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, color);
    ReleaseDC(nullptr, dc);

    uint32_t* px = static_cast<uint32_t*>(bits);
    COLORREF c = i == Icon::Active ? RGB(239, 77, 84) : i == Icon::Error ? RGB(245, 166, 35)
               : i == Icon::Paused ? RGB(128, 128, 128) : RGB(64, 128, 255);
    float cr = GetRValue(c), cg = GetGValue(c), cb = GetBValue(c);
    for (int y = 0; y < S; ++y)
        for (int x = 0; x < S; ++x) {
            float dx = x + 0.5f - S / 2.f, dy = y + 0.5f - S / 2.f;
            float d = std::sqrt(dx * dx + dy * dy);
            float a = d < S / 2.f - 1 ? 1.f : (d < S / 2.f ? S / 2.f - d : 0.f);  // soft edge
            // mic body (rounded rectangle) + stand
            bool body = (std::fabs(dx) < 3.5f && dy > -9 && dy < 3) ||
                        (dy >= 3 && dy < 4.5f && std::fabs(dx) < 3.5f && (dx * dx + (dy - 3) * (dy - 3)) < 12.5f) ||
                        (dy <= -9 && dy > -12.5f && (dx * dx + (dy + 9) * (dy + 9)) < 12.5f);
            bool arc = (dy > -2 && dy < 8 && std::fabs(std::sqrt(dx * dx + (dy - 1) * (dy - 1)) - 7.f) < 1.1f && dy > 1);
            bool stem = (std::fabs(dx) < 1.1f && dy >= 8 && dy < 11.5f) || (std::fabs(dx) < 4.5f && dy >= 10.5f && dy < 12);
            bool white = body || arc || stem;
            float r = white ? 255 : cr, g = white ? 255 : cg, b = white ? 255 : cb;
            uint32_t A = (uint32_t)(a * 255);
            px[y * S + x] = (A << 24) | ((uint32_t)(r * a) << 16) | ((uint32_t)(g * a) << 8) | (uint32_t)(b * a);
        }
    HBITMAP mask = CreateBitmap(S, S, 1, 1, nullptr);
    ICONINFO ii{TRUE, 0, 0, mask, color};
    HICON icon = CreateIconIndirect(&ii);
    SelectObject(mem, old);
    DeleteDC(mem);
    DeleteObject(color);
    DeleteObject(mask);
    return icon;
}

bool Tray::create(HWND hwnd, UINT msg) {
    for (int i = 0; i < 4; ++i) icons_[i] = make_icon((Icon)i);
    nid_ = {};
    nid_.cbSize = sizeof(nid_);
    nid_.hWnd = hwnd;
    nid_.uID = 1;
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid_.uCallbackMessage = msg;
    nid_.hIcon = icons_[0];
    lstrcpynW(nid_.szTip, L"VoiceController", ARRAYSIZE(nid_.szTip));
    added_ = Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE;
    return added_;
}

void Tray::re_add() {
    if (nid_.hWnd) added_ = Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE;
}

void Tray::set_icon(Icon i) {
    nid_.hIcon = icons_[(int)i];
    nid_.uFlags = NIF_ICON;
    if (added_) Shell_NotifyIconW(NIM_MODIFY, &nid_);
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
}

void Tray::set_tooltip(const std::wstring& t) {
    lstrcpynW(nid_.szTip, t.c_str(), ARRAYSIZE(nid_.szTip));
    nid_.uFlags = NIF_TIP;
    if (added_) Shell_NotifyIconW(NIM_MODIFY, &nid_);
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
}

Tray::~Tray() {
    if (added_) Shell_NotifyIconW(NIM_DELETE, &nid_);
    for (auto& i : icons_) if (i) DestroyIcon(i);
}

}  // namespace vc
