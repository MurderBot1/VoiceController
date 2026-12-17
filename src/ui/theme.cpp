#include "ui/theme.h"

#include <commctrl.h>
#include <dwmapi.h>

#include <algorithm>
#include <set>

#include "util.h"

#pragma comment(lib, "dwmapi.lib")

using Microsoft::WRL::ComPtr;

namespace vc::ui {
namespace {

const Palette kLight = {
    0xF3F4F7,  // bg
    0xFFFFFF,  // card
    0xE3E6EC,  // border
    0x141824,  // text
    0x677084,  // sub
    0x3D6DF2,  // accent
    0x2D58D6,  // accent_hover
    0xFFFFFF,  // accent_text
    0xF6F7FA,  // input_bg
    0xD6DAE3,  // input_border
    0xE4E7EE,  // track
    0x1F9D5B,  // ok
    0xD64545,  // danger
    0xEDEFF4,  // hover_fill
    0xA8AFBF,  // disabled
};
const Palette kDark = {
    0x0F1115, 0x171A20, 0x2A2F3A, 0xECEFF5, 0x98A1B3, 0x5B8CFF, 0x7AA2FF, 0x0B1020,
    0x0E1014, 0x353B48, 0x262B35, 0x3DD68C, 0xFF6B6B, 0x20242C, 0x586072,
};

std::string g_mode = "system";
HBRUSH g_brush_bg = nullptr, g_brush_input = nullptr, g_brush_card = nullptr;
bool g_brush_dark = false, g_brush_init = false;

bool system_dark() {
    DWORD v = 1, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                     RRF_RT_REG_DWORD, nullptr, &v, &sz) != ERROR_SUCCESS)
        return false;
    return v == 0;
}

void ensure_brushes() {
    bool dark = is_dark();
    if (g_brush_init && g_brush_dark == dark) return;
    for (HBRUSH* b : {&g_brush_bg, &g_brush_input, &g_brush_card}) if (*b) DeleteObject(*b);
    const Palette& p = palette();
    g_brush_bg = CreateSolidBrush(colorref(p.bg));
    g_brush_input = CreateSolidBrush(colorref(p.input_bg));
    g_brush_card = CreateSolidBrush(colorref(p.card));
    g_brush_dark = dark;
    g_brush_init = true;
}

// Undocumented uxtheme ordinals that make popup menus follow the app theme (Windows 10 1903+ / 11).
void set_app_menu_mode(bool dark) {
    static HMODULE ux = LoadLibraryW(L"uxtheme.dll");
    if (!ux) return;
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    auto setmode = (SetPreferredAppModeFn)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    auto flush = (FlushMenuThemesFn)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    if (setmode) setmode(dark ? 2 /*ForceDark*/ : 3 /*ForceLight*/);
    if (flush) flush();
}

std::set<HWND>& hovered() { static std::set<HWND> s; return s; }

LRESULT CALLBACK hover_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    switch (m) {
    case WM_MOUSEMOVE:
        if (!hovered().count(h)) {
            hovered().insert(h);
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, h, 0};
            TrackMouseEvent(&t);
            InvalidateRect(h, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        hovered().erase(h);
        InvalidateRect(h, nullptr, FALSE);
        break;
    case WM_NCDESTROY:
        hovered().erase(h);
        RemoveWindowSubclass(h, hover_proc, 1);
        break;
    case WM_ERASEBKGND: return 1;
    }
    return DefSubclassProc(h, m, w, l);
}

}  // namespace

void set_mode(const std::string& m) {
    g_mode = (m == "light" || m == "dark") ? m : "system";
    set_app_menu_mode(is_dark());
}
const std::string& mode() { return g_mode; }
bool is_dark() { return g_mode == "dark" || (g_mode == "system" && system_dark()); }
const Palette& palette() { return is_dark() ? kDark : kLight; }
HBRUSH brush_bg() { ensure_brushes(); return g_brush_bg; }
HBRUSH brush_input() { ensure_brushes(); return g_brush_input; }
HBRUSH brush_card() { ensure_brushes(); return g_brush_card; }

void apply_window_theme(HWND hwnd) {
    BOOL dark = is_dark();
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));  // pre-20H1 builds
    int round = 2;                                          // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &round, sizeof(round));
    COLORREF cap = colorref(palette().bg);
    DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &cap, sizeof(cap));
    COLORREF txt = colorref(palette().text);
    DwmSetWindowAttribute(hwnd, 36 /*DWMWA_TEXT_COLOR*/, &txt, sizeof(txt));
    set_app_menu_mode(dark);
}

// ---------------------------------------------------------------------------------------------- Canvas
namespace {
ComPtr<ID2D1Factory> g_d2d;
ComPtr<IDWriteFactory> g_dw;

struct StyleSpec { float size; DWRITE_FONT_WEIGHT weight; };
StyleSpec spec(Style s) {
    switch (s) {
    case Style::Title: return {24.f, DWRITE_FONT_WEIGHT_SEMI_BOLD};
    case Style::Subtitle: return {13.f, DWRITE_FONT_WEIGHT_NORMAL};
    case Style::H2: return {15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD};
    case Style::Label: return {12.f, DWRITE_FONT_WEIGHT_MEDIUM};
    case Style::Body: return {13.5f, DWRITE_FONT_WEIGHT_NORMAL};
    case Style::Small: return {12.f, DWRITE_FONT_WEIGHT_NORMAL};
    case Style::Bold: return {13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD};
    default: return {13.5f, DWRITE_FONT_WEIGHT_MEDIUM};
    }
}
}  // namespace

bool Canvas::init(float scale) {
    scale_ = scale;
    if (!g_d2d && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, g_d2d.GetAddressOf()))) return false;
    if (!g_dw && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(g_dw.GetAddressOf()))))
        return false;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 0, 0,
        D2D1_RENDER_TARGET_USAGE_GDI_COMPATIBLE);
    if (FAILED(g_d2d->CreateDCRenderTarget(&props, rt_.GetAddressOf()))) return false;
    rt_->CreateSolidColorBrush(col(0xFFFFFF), brush_.GetAddressOf());
    for (int i = 0; i < 8; ++i) {
        StyleSpec sp = spec((Style)i);
        g_dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, sp.weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               sp.size * scale, L"en-us", fmt_[i].GetAddressOf());
        if (!fmt_[i])
            g_dw->CreateTextFormat(L"Segoe UI", nullptr, sp.weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sp.size * scale,
                                   L"en-us", fmt_[i].GetAddressOf());
        if (!fmt_[i]) return false;
    }
    return true;
}

bool Canvas::begin(HDC dc, const RECT& rc) {
    if (!rt_ || FAILED(rt_->BindDC(dc, &rc))) return false;
    rt_->BeginDraw();
    return true;
}
void Canvas::end() { if (rt_) rt_->EndDraw(); }
void Canvas::clear(D2D1_COLOR_F c) { rt_->Clear(c); }

void Canvas::fill_round(const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c) {
    brush_->SetColor(c);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(r, radius * scale_, radius * scale_), brush_.Get());
}
void Canvas::stroke_round(const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c, float w) {
    brush_->SetColor(c);
    D2D1_RECT_F in = D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(in, radius * scale_, radius * scale_), brush_.Get(), w);
}
void Canvas::fill_ellipse(float cx, float cy, float rx, float ry, D2D1_COLOR_F c) {
    brush_->SetColor(c);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), brush_.Get());
}
void Canvas::line(float x1, float y1, float x2, float y2, D2D1_COLOR_F c, float w) {
    brush_->SetColor(c);
    rt_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush_.Get(), w);
}

void Canvas::text(const std::wstring& t, const D2D1_RECT_F& r, Style st, D2D1_COLOR_F c, Align a, bool vcenter, bool wrap) {
    if (t.empty()) return;
    auto& f = fmt_[(int)st];
    f->SetTextAlignment(a == Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER : a == Align::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    f->SetParagraphAlignment(vcenter ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    ComPtr<IDWriteTextLayout> l;
    g_dw->CreateTextLayout(t.c_str(), (UINT32)t.size(), f.Get(), std::max(1.f, r.right - r.left), std::max(1.f, r.bottom - r.top), l.GetAddressOf());
    if (!l) return;
    if (!wrap) {
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> ell;
        g_dw->CreateEllipsisTrimmingSign(f.Get(), ell.GetAddressOf());
        l->SetTrimming(&trim, ell.Get());
    }
    brush_->SetColor(c);
    rt_->DrawTextLayout(D2D1::Point2F(r.left, r.top), l.Get(), brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

float Canvas::text_height(const std::wstring& t, Style st, float width) {
    auto& f = fmt_[(int)st];
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    ComPtr<IDWriteTextLayout> l;
    g_dw->CreateTextLayout(t.c_str(), (UINT32)t.size(), f.Get(), width, 10000.f, l.GetAddressOf());
    if (!l) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    return m.height;
}

HFONT Canvas::gdi_font(Style st) const {
    StyleSpec sp = spec(st);
    return CreateFontW(-(int)(sp.size * scale_ + 0.5f), 0, 0, 0, sp.weight >= DWRITE_FONT_WEIGHT_SEMI_BOLD ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI Variable Text");
}

// ---------------------------------------------------------------------------------------------- Buttons
void enable_hover(HWND h) { SetWindowSubclass(h, hover_proc, 1, 0); }
bool is_hovered(HWND h) { return hovered().count(h) != 0; }

void draw_button(Canvas& cv, const DRAWITEMSTRUCT& di, const BtnInfo& b) {
    const Palette& p = palette();
    RECT rc = di.rcItem;
    float w = (float)(rc.right - rc.left), h = (float)(rc.bottom - rc.top);
    float s = cv.s();
    bool hover = is_hovered(di.hwndItem);
    bool down = (di.itemState & ODS_SELECTED) != 0;
    bool disabled = (di.itemState & ODS_DISABLED) != 0;
    if (!cv.begin(di.hDC, rc)) return;
    cv.clear(col(b.surface));
    D2D1_RECT_F r = D2D1::RectF(0, 0, w, h);

    switch (b.kind) {
    case BtnKind::Primary: {
        unsigned fill = disabled ? p.disabled : (down || hover ? p.accent_hover : p.accent);
        cv.fill_round(r, 9, col(fill));
        cv.text(b.text, r, Style::Button, col(p.accent_text), Align::Center, true);
        break;
    }
    case BtnKind::Secondary: {
        cv.fill_round(r, 9, col(hover || down ? p.hover_fill : b.surface));
        cv.stroke_round(r, 9, col(hover ? p.accent : p.input_border));
        cv.text(b.text, r, Style::Button, col(disabled ? p.disabled : p.text), Align::Center, true);
        break;
    }
    case BtnKind::Dropdown: {
        cv.fill_round(r, 9, col(disabled ? p.card : p.input_bg));
        cv.stroke_round(r, 9, col(hover && !disabled ? p.accent : p.input_border));
        D2D1_RECT_F tr = D2D1::RectF(12 * s, 0, w - 34 * s, h);
        cv.text(b.text, tr, Style::Body, col(disabled ? p.disabled : p.text), Align::Left, true);
        float cx = w - 18 * s, cy = h / 2;
        D2D1_COLOR_F c = col(disabled ? p.disabled : p.sub);
        cv.line(cx - 4 * s, cy - 2 * s, cx, cy + 2 * s, c, 1.6f * s);
        cv.line(cx, cy + 2 * s, cx + 4 * s, cy - 2 * s, c, 1.6f * s);
        break;
    }
    case BtnKind::Chevron: {
        cv.fill_round(r, 9, col(hover || down ? p.hover_fill : p.input_bg));
        cv.stroke_round(r, 9, col(hover ? p.accent : p.input_border));
        float cx = w / 2, cy = h / 2;
        D2D1_COLOR_F c = col(disabled ? p.disabled : p.sub);
        cv.line(cx - 4 * s, cy - 2 * s, cx, cy + 2 * s, c, 1.6f * s);
        cv.line(cx, cy + 2 * s, cx + 4 * s, cy - 2 * s, c, 1.6f * s);
        break;
    }
    case BtnKind::Segment: {
        if (b.selected) {
            cv.fill_round(r, 8, col(p.accent));
            cv.text(b.text, r, Style::Button, col(p.accent_text), Align::Center, true);
        } else {
            cv.fill_round(r, 8, col(hover ? p.hover_fill : b.surface));
            cv.stroke_round(r, 8, col(p.input_border));
            cv.text(b.text, r, Style::Button, col(p.sub), Align::Center, true);
        }
        break;
    }
    case BtnKind::Nav: {
        float rr = 10;
        if (b.selected) cv.fill_round(r, rr, col(p.accent, 0.16f));
        else if (hover || down) cv.fill_round(r, rr, col(p.hover_fill));
        D2D1_COLOR_F ic = col(b.selected ? p.accent : p.sub);
        float cx = 26 * s, cy = h / 2;
        float lw = 1.6f * s;
        if (b.icon == 0) {  // sliders
            for (int i = -1; i <= 1; ++i) {
                float y = cy + i * 6 * s;
                cv.line(cx - 8 * s, y, cx + 8 * s, y, ic, lw);
                cv.fill_ellipse(cx + (i == 0 ? -2.f : (i < 0 ? 3.f : -4.f)) * s, y, 2.6f * s, 2.6f * s, ic);
            }
        } else if (b.icon == 1) {  // sparkle
            cv.line(cx, cy - 9 * s, cx, cy + 9 * s, ic, lw);
            cv.line(cx - 9 * s, cy, cx + 9 * s, cy, ic, lw);
            cv.line(cx - 5 * s, cy - 5 * s, cx + 5 * s, cy + 5 * s, ic, lw);
            cv.line(cx - 5 * s, cy + 5 * s, cx + 5 * s, cy - 5 * s, ic, lw);
        } else if (b.icon == 3) {  // wrench
            cv.line(cx - 8 * s, cy + 8 * s, cx + 3 * s, cy - 3 * s, ic, 2.2f * s);
            cv.stroke_round(D2D1::RectF(cx + 0 * s, cy - 10 * s, cx + 10 * s, cy), 5, ic, lw);
        } else {  // speech bubble
            cv.stroke_round(D2D1::RectF(cx - 9 * s, cy - 8 * s, cx + 9 * s, cy + 5 * s), 4, ic, lw);
            cv.line(cx - 4 * s, cy + 5 * s, cx - 6 * s, cy + 9 * s, ic, lw);
            cv.line(cx - 6 * s, cy + 9 * s, cx, cy + 5 * s, ic, lw);
        }
        cv.text(b.text, D2D1::RectF(48 * s, 0, w - 8 * s, h), Style::Button, col(b.selected ? p.accent : p.text), Align::Left, true);
        break;
    }
    case BtnKind::Toggle: {
        // switch on the right, label on the left
        float sw = 40 * s, sh = 22 * s;
        float sx = w - sw, sy = (h - sh) / 2;
        D2D1_RECT_F track = D2D1::RectF(sx, sy, sx + sw, sy + sh);
        cv.fill_round(track, 11, col(b.selected ? (hover ? p.accent_hover : p.accent) : (hover ? p.input_border : p.track)));
        float kx = b.selected ? sx + sw - sh / 2 : sx + sh / 2;
        cv.fill_ellipse(kx, sy + sh / 2, sh / 2 - 3 * s, sh / 2 - 3 * s, col(b.selected ? p.accent_text : (is_dark() ? 0xC9CFDB : 0xFFFFFF)));
        cv.text(b.text, D2D1::RectF(0, 0, sx - 10 * s, h), Style::Body, col(p.text), Align::Left, true);
        break;
    }
    }
    cv.end();
}

}  // namespace vc::ui
