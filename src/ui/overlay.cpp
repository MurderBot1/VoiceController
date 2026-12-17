#include "ui/overlay.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

#include "util.h"

using Microsoft::WRL::ComPtr;

namespace vc {

struct Overlay::D2D {
    ComPtr<ID2D1Factory> factory;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<ID2D1DCRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteTextFormat> status_fmt, body_fmt, detail_fmt;
    float scale = 1.f;
};

namespace {
constexpr UINT_PTR kAnimTimer = 1;
constexpr wchar_t kClass[] = L"VoiceControllerOverlay";

D2D1_COLOR_F rgba(float r, float g, float b, float a = 1.f) { return D2D1::ColorF(r, g, b, a); }

D2D1_COLOR_F accent_for(HudKind k) {
    switch (k) {
    case HudKind::Listening: return rgba(0.94f, 0.30f, 0.33f);
    case HudKind::Transcribing: return rgba(0.96f, 0.72f, 0.25f);
    case HudKind::Thinking: return rgba(0.45f, 0.62f, 1.00f);
    case HudKind::Running: return rgba(0.62f, 0.50f, 1.00f);
    case HudKind::Done: return rgba(0.31f, 0.82f, 0.53f);
    case HudKind::Error: return rgba(1.00f, 0.38f, 0.38f);
    default: return rgba(0.70f, 0.74f, 0.80f);
    }
}
}  // namespace

Overlay::~Overlay() {
    if (hwnd_) DestroyWindow(hwnd_);
    if (mem_dc_) {
        if (old_bmp_) SelectObject(mem_dc_, old_bmp_);
        DeleteDC(mem_dc_);
    }
    if (dib_) DeleteObject(dib_);
    delete d2d_;
}

bool Overlay::create(HINSTANCE inst) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.lpszClassName = kClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                            kClass, L"VoiceController HUD", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, inst, this);
    if (!hwnd_) return false;

    d2d_ = new D2D();
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_->factory.GetAddressOf()))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(d2d_->dwrite.GetAddressOf()))))
        return false;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        0, 0, D2D1_RENDER_TARGET_USAGE_GDI_COMPATIBLE);
    if (FAILED(d2d_->factory->CreateDCRenderTarget(&props, d2d_->rt.GetAddressOf()))) return false;
    d2d_->rt->CreateSolidColorBrush(rgba(1, 1, 1), d2d_->brush.GetAddressOf());

    UINT dpi = GetDpiForWindow(hwnd_);
    d2d_->scale = dpi ? dpi / 96.f : 1.f;
    float s = d2d_->scale;
    auto mk = [&](float size, DWRITE_FONT_WEIGHT w, ComPtr<IDWriteTextFormat>& out) {
        d2d_->dwrite->CreateTextFormat(L"Segoe UI Variable Text", nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                       DWRITE_FONT_STRETCH_NORMAL, size * s, L"en-us", out.GetAddressOf());
        if (!out) d2d_->dwrite->CreateTextFormat(L"Segoe UI", nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                                 DWRITE_FONT_STRETCH_NORMAL, size * s, L"en-us", out.GetAddressOf());
        if (out) out->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    };
    mk(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, d2d_->status_fmt);
    mk(15.f, DWRITE_FONT_WEIGHT_NORMAL, d2d_->body_fmt);
    mk(12.f, DWRITE_FONT_WEIGHT_NORMAL, d2d_->detail_fmt);
    return d2d_->status_fmt && d2d_->body_fmt && d2d_->detail_fmt;
}

void Overlay::configure(const std::string& corner, double opacity, const std::string& monitor) {
    corner_ = corner;
    monitor_ = monitor == "active" ? "active" : "primary";
    opacity_ = std::clamp(opacity, 0.3, 1.0);
    if (kind_ != HudKind::Hidden) render();
}

void Overlay::show(HudKind kind, const std::wstring& status, const std::wstring& transcript,
                   const std::wstring& detail, double autohide) {
    bool was_hidden = kind_ == HudKind::Hidden;
    kind_ = kind;
    status_ = status;
    transcript_ = transcript;
    detail_ = detail;
    ULONGLONG now = GetTickCount64();
    if (was_hidden) { shown_at_ = now; std::fill(std::begin(bars_), std::end(bars_), 0.f); }
    hide_at_ = autohide > 0 ? now + (ULONGLONG)(autohide * 1000) : 0;
    render();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetTimer(hwnd_, kAnimTimer, 33, nullptr);
}

void Overlay::hide() {
    kind_ = HudKind::Hidden;
    KillTimer(hwnd_, kAnimTimer);
    ShowWindow(hwnd_, SW_HIDE);
}

LRESULT CALLBACK Overlay::wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    }
    auto* self = reinterpret_cast<Overlay*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_TIMER && self) { self->on_timer(w); return 0; }
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(h, m, w, l);
}

void Overlay::on_timer(UINT_PTR id) {
    if (id != kAnimTimer || kind_ == HudKind::Hidden) return;
    ULONGLONG now = GetTickCount64();
    if (hide_at_ && now >= hide_at_ + 250) { hide(); return; }
    if (kind_ == HudKind::Listening) {
        float lv = level_src_ ? level_src_() : 0.f;
        level_ = lv;
        for (int i = 0; i < 23; ++i) bars_[i] = bars_[i + 1];
        bars_[23] = lv;
    }
    render();
}

bool Overlay::ensure_surface(int w, int h) {
    if (mem_dc_ && w == surf_w_ && h == surf_h_) return true;
    HDC screen = GetDC(nullptr);
    if (!mem_dc_) mem_dc_ = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    void* bits = nullptr;
    HBITMAP nb = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!nb) return false;
    HGDIOBJ prev = SelectObject(mem_dc_, nb);
    if (!old_bmp_) old_bmp_ = (HBITMAP)prev;
    if (dib_) DeleteObject(dib_);
    dib_ = nb;
    surf_w_ = w;
    surf_h_ = h;
    return true;
}

void Overlay::render() {
    if (!d2d_ || !hwnd_) return;
    const float s = d2d_->scale;
    const float W = 380.f * s, pad = 16.f * s, gap = 6.f * s, textW = W - 2 * pad - 14.f * s;
    const float meterH = kind_ == HudKind::Listening ? 26.f * s : 0.f;

    auto layout = [&](const std::wstring& t, IDWriteTextFormat* f, float maxH) -> ComPtr<IDWriteTextLayout> {
        ComPtr<IDWriteTextLayout> l;
        if (t.empty()) return l;
        d2d_->dwrite->CreateTextLayout(t.c_str(), (UINT32)t.size(), f, textW, maxH, l.GetAddressOf());
        if (l) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ell;
            d2d_->dwrite->CreateEllipsisTrimmingSign(f, ell.GetAddressOf());
            l->SetTrimming(&trim, ell.Get());
        }
        return l;
    };
    auto height = [](IDWriteTextLayout* l) {
        if (!l) return 0.f;
        DWRITE_TEXT_METRICS tm{};
        l->GetMetrics(&tm);
        return tm.height;
    };
    auto st = layout(status_, d2d_->status_fmt.Get(), 24.f * s);
    auto tr = layout(transcript_, d2d_->body_fmt.Get(), 62.f * s);
    auto de = layout(detail_, d2d_->detail_fmt.Get(), 90.f * s);
    float stH = height(st.Get()), trH = height(tr.Get()), deH = height(de.Get());
    float H = pad + stH + (trH ? gap + trH : 0) + (deH ? gap + deH : 0) + (meterH ? gap + meterH : 0) + pad;

    int w = (int)std::ceil(W), h = (int)std::ceil(H);
    if (!ensure_surface(w, h)) return;

    RECT rc{0, 0, w, h};
    d2d_->rt->BindDC(mem_dc_, &rc);
    d2d_->rt->BeginDraw();
    d2d_->rt->Clear(rgba(0, 0, 0, 0));
    auto& br = d2d_->brush;
    D2D1_ROUNDED_RECT card = D2D1::RoundedRect(D2D1::RectF(1, 1, (float)w - 1, (float)h - 1), 14.f * s, 14.f * s);
    br->SetColor(rgba(0.075f, 0.082f, 0.10f, (float)opacity_));
    d2d_->rt->FillRoundedRectangle(card, br.Get());
    br->SetColor(rgba(1, 1, 1, 0.10f));
    d2d_->rt->DrawRoundedRectangle(card, br.Get(), 1.f);

    // accent dot (pulses while listening)
    ULONGLONG t = GetTickCount64() - shown_at_;
    float pulse = kind_ == HudKind::Listening ? 0.75f + 0.25f * std::sin(t / 140.f) : 1.f;
    D2D1_COLOR_F ac = accent_for(kind_);
    br->SetColor(D2D1::ColorF(ac.r, ac.g, ac.b, 0.25f * pulse));
    d2d_->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 5 * s, pad + stH / 2), 9 * s * pulse, 9 * s * pulse), br.Get());
    br->SetColor(ac);
    d2d_->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 5 * s, pad + stH / 2), 5 * s, 5 * s), br.Get());

    float x = pad + 14 * s, y = pad;
    if (st) { br->SetColor(rgba(0.93f, 0.95f, 0.98f)); d2d_->rt->DrawTextLayout(D2D1::Point2F(x, y), st.Get(), br.Get()); y += stH; }
    if (tr) { y += gap; br->SetColor(rgba(1, 1, 1, 0.96f)); d2d_->rt->DrawTextLayout(D2D1::Point2F(x, y), tr.Get(), br.Get()); y += trH; }
    if (de) { y += gap; br->SetColor(rgba(0.72f, 0.77f, 0.85f)); d2d_->rt->DrawTextLayout(D2D1::Point2F(x, y), de.Get(), br.Get()); y += deH; }
    if (meterH > 0) {
        y += gap;
        const int N = 24;
        float bw = (W - 2 * pad) / N, base = y + meterH;
        for (int i = 0; i < N; ++i) {
            float v = std::clamp(bars_[i], 0.f, 1.f);
            float bh = std::max(3.f * s, v * meterH);
            br->SetColor(D2D1::ColorF(ac.r, ac.g, ac.b, 0.35f + 0.65f * v));
            d2d_->rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(pad + i * bw + 1.5f * s, base - bh, pad + (i + 1) * bw - 1.5f * s, base), 2 * s, 2 * s),
                br.Get());
        }
    }
    d2d_->rt->EndDraw();

    // position on the chosen monitor (default: the main one), above the taskbar
    HMONITOR mon = monitor_ == "active" ? MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY)
                                        : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    int margin = (int)(16 * s);
    POINT pos{corner_ == "bottom_left" ? mi.rcWork.left + margin : mi.rcWork.right - w - margin, mi.rcWork.bottom - h - margin};
    SIZE size{w, h};
    POINT src{0, 0};
    BYTE alpha = 255;
    if (hide_at_) {
        ULONGLONG now = GetTickCount64();
        if (now > hide_at_) alpha = (BYTE)std::clamp(255.0 * (1.0 - (now - hide_at_) / 250.0), 0.0, 255.0);
    }
    BLENDFUNCTION bf{AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
    HDC screen = GetDC(nullptr);
    UpdateLayeredWindow(hwnd_, screen, &pos, &size, mem_dc_, &src, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
}

}  // namespace vc
