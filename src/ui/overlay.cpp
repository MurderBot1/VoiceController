#include "ui/overlay.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

#include "ui/theme.h"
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
constexpr UINT_PTR kTimer = 1;
constexpr wchar_t kClass[] = L"VoiceControllerOverlay";
constexpr int kMaxVisibleCards = 6;

D2D1_COLOR_F accent_for(HudKind k) {
    switch (k) {
    case HudKind::Listening: return ui::col(0xEF4D54);
    case HudKind::Transcribing: return ui::col(0xF5B83F);
    case HudKind::Thinking: return ui::col(0x739EFF);
    case HudKind::Running: return ui::col(0x9F80FF);
    case HudKind::Done: return ui::col(0x4FD187);
    case HudKind::Error: return ui::col(0xFF6161);
    case HudKind::Dictating: return ui::col(0x22C7C7);
    default: return ui::col(0xB3BDCC);
    }
}
bool is_animated(HudKind k) {
    return k == HudKind::Listening || k == HudKind::Dictating || k == HudKind::Transcribing || k == HudKind::Thinking || k == HudKind::Running;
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
    hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"VoiceController HUD", WS_POPUP, 0, 0, 10, 10,
                            nullptr, nullptr, inst, this);
    if (!hwnd_) return false;

    d2d_ = new D2D();
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_->factory.GetAddressOf()))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(d2d_->dwrite.GetAddressOf()))))
        return false;
    if (!make_target()) return false;

    UINT dpi = GetDpiForWindow(hwnd_);
    d2d_->scale = dpi ? dpi / 96.f : 1.f;
    float s = d2d_->scale;
    auto mk = [&](float size, DWRITE_FONT_WEIGHT w, ComPtr<IDWriteTextFormat>& out) {
        d2d_->dwrite->CreateTextFormat(L"Segoe UI Variable Text", nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size * s, L"en-us",
                                       out.GetAddressOf());
        if (!out) d2d_->dwrite->CreateTextFormat(L"Segoe UI", nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size * s, L"en-us",
                                                 out.GetAddressOf());
        if (out) out->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    };
    mk(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, d2d_->status_fmt);
    mk(15.f, DWRITE_FONT_WEIGHT_NORMAL, d2d_->body_fmt);
    mk(12.f, DWRITE_FONT_WEIGHT_NORMAL, d2d_->detail_fmt);
    return d2d_->status_fmt && d2d_->body_fmt && d2d_->detail_fmt;
}

bool Overlay::make_target() {
    d2d_->rt.Reset();
    d2d_->brush.Reset();
    // SOFTWARE: the cards are simple 2D shapes and text; a hardware target can be lost (GPU reset, sleep/resume, driver
    // update) and then silently draws nothing, which left the HUD blank after the app had run for hours.
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 0, 0,
        D2D1_RENDER_TARGET_USAGE_GDI_COMPATIBLE);
    if (FAILED(d2d_->factory->CreateDCRenderTarget(&props, d2d_->rt.GetAddressOf()))) return false;
    return SUCCEEDED(d2d_->rt->CreateSolidColorBrush(ui::col(0xFFFFFF), d2d_->brush.GetAddressOf()));
}

void Overlay::recover_target() {
    if (recovering_) return;
    recovering_ = true;
    log("HUD draw failed; recreating the render target");
    if (make_target()) render();
    recovering_ = false;
}

void Overlay::configure(const std::string& corner, double opacity, const std::string& monitor) {
    corner_ = corner;
    monitor_ = monitor == "active" ? "active" : "primary";
    opacity_ = std::clamp(opacity, 0.3, 1.0);
    if (!cards_.empty()) render();
}

// ------------------------------------------------------------------------------------------ card model
Overlay::Card* Overlay::find(int id) {
    for (auto& c : cards_) if (c.id == id) return &c;
    return nullptr;
}
bool Overlay::has_card(int id) const {
    for (auto& c : cards_) if (c.id == id) return true;
    return false;
}

void Overlay::upsert(Card c) {
    if (Card* e = find(c.id)) {
        c.shown_at = e->shown_at;
        *e = std::move(c);
    } else {
        c.shown_at = GetTickCount64();
        cards_.push_back(std::move(c));
    }
    render();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    update_timer();
}

void Overlay::show_card(int id, HudKind kind, const std::wstring& status, const std::wstring& transcript, const std::wstring& detail,
                        unsigned long long ttl_ms, int message_count) {
    Card c{id, kind, status, transcript, detail, ttl_ms ? GetTickCount64() + ttl_ms : 0, message_count, 0};
    upsert(std::move(c));
}

void Overlay::remove_card(int id) {
    auto it = std::remove_if(cards_.begin(), cards_.end(), [&](const Card& c) { return c.id == id; });
    if (it == cards_.end()) return;
    cards_.erase(it, cards_.end());
    if (selected_ == id) selected_ = 0;
    if (hover_close_ == id) hover_close_ = 0;
    if (hover_card_ == id) hover_card_ = 0;
    render();
    update_timer();
}

void Overlay::show(HudKind kind, const std::wstring& status, const std::wstring& transcript, const std::wstring& detail, double autohide) {
    if (kind == HudKind::Listening || kind == HudKind::Dictating) {
        if (!has_card(kListenId)) std::fill(std::begin(bars_), std::end(bars_), 0.f);
        show_card(kListenId, kind, status, transcript, detail, 0);
        return;
    }
    // A finished/started recording replaces the listening card.
    if (kind == HudKind::Transcribing || kind == HudKind::Thinking) remove_card(kListenId);
    // Toasts always auto-hide (default 5 s); they are not conversations.
    show_card(kToastId, kind, status, transcript, detail, (unsigned long long)((autohide > 0 ? autohide : 5.0) * 1000));
}

void Overlay::hide() { remove_card(kToastId); }

void Overlay::set_selected(int id) {
    if (selected_ == id) return;
    selected_ = id;
    if (!cards_.empty()) render();
}

bool Overlay::animated() const {
    for (auto& c : cards_) if (is_animated(c.kind)) return true;
    return false;
}

void Overlay::update_timer() {
    if (cards_.empty()) {
        KillTimer(hwnd_, kTimer);
        timer_interval_ = 0;
        ShowWindow(hwnd_, SW_HIDE);
        return;
    }
    UINT want = animated() ? 33 : 500;
    if (timer_interval_ != want) {
        SetTimer(hwnd_, kTimer, want, nullptr);
        timer_interval_ = want;
    }
}

void Overlay::on_timer() {
    ULONGLONG now = GetTickCount64();
    // expire cards (copy ids first: handlers may modify the list)
    std::vector<int> expired;
    for (auto& c : cards_) if (c.expires && now >= c.expires) expired.push_back(c.id);
    for (int id : expired) {
        if (id > 0 && on_dismiss_) on_dismiss_(id);  // the app tears the conversation down, which removes the card
        remove_card(id);
    }
    if (cards_.empty()) return;
    if (Card* l = find(kListenId)) {
        float lv = level_src_ ? level_src_() : 0.f;
        for (int i = 0; i < 23; ++i) bars_[i] = bars_[i + 1];
        bars_[23] = lv;
        (void)l;
    }
    if (animated()) render();
}

// ------------------------------------------------------------------------------------------ input
LRESULT CALLBACK Overlay::wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto* self = reinterpret_cast<Overlay*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (self) {
        switch (m) {
        case WM_TIMER: self->on_timer(); return 0;
        case WM_DISPLAYCHANGE:
            if (self->make_target() && !self->cards_.empty()) self->render();
            return 0;
        case WM_MOUSEMOVE: self->handle_move(POINT{GET_X_LPARAM(l), GET_Y_LPARAM(l)}); return 0;
        case WM_MOUSELEAVE:
            self->tracking_ = false;
            if (self->hover_close_ || self->hover_card_) { self->hover_close_ = self->hover_card_ = 0; self->render(); }
            return 0;
        case WM_LBUTTONUP: self->handle_click(POINT{GET_X_LPARAM(l), GET_Y_LPARAM(l)}); return 0;
        case WM_SETCURSOR:
            if (self->hover_close_ || self->hover_card_ > 0) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
            break;
        }
    }
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, w, l);
}

void Overlay::handle_move(POINT pt) {
    if (!tracking_) {
        TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&t);
        tracking_ = true;
    }
    int hc = 0, hk = 0;
    for (auto& h : hits_) {
        if (PtInRect(&h.close, pt)) hc = h.id;
        else if (PtInRect(&h.card, pt) && h.id > 0) hk = h.id;
        if (PtInRect(&h.card, pt) && !hc && !hk) hk = h.id;
    }
    if (hc != hover_close_ || hk != hover_card_) {
        hover_close_ = hc;
        hover_card_ = hk;
        render();
    }
}

void Overlay::handle_click(POINT pt) {
    for (auto h : hits_) {
        if (!PtInRect(&h.card, pt)) continue;
        if (PtInRect(&h.close, pt)) {
            int id = h.id;
            if (id > 0) { if (on_dismiss_) on_dismiss_(id); }
            remove_card(id);
            return;
        }
        if (h.id > 0) {
            int id = h.id;
            if (on_select_) on_select_(id);  // the app decides (select / deselect)
        }
        return;
    }
}

// ------------------------------------------------------------------------------------------ drawing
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
    if (cards_.empty()) { hits_.clear(); return; }
    const ui::Palette& pal = ui::palette();
    const float s = d2d_->scale;
    const float W = 380.f * s, pad = 16.f * s, gap = 6.f * s, card_gap = 10.f * s, textW = W - 2 * pad - 14.f * s - 22.f * s;

    // Draw order (top to bottom): conversations, toast, listening. Only the newest few are shown.
    std::vector<Card*> order;
    for (auto& c : cards_) if (c.id > 0) order.push_back(&c);
    if (Card* t = find(kToastId)) order.push_back(t);
    if (Card* l = find(kListenId)) order.push_back(l);
    int hidden = 0;
    while ((int)order.size() > kMaxVisibleCards) { order.erase(order.begin()); ++hidden; }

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

    struct Prepared {
        Card* c;
        ComPtr<IDWriteTextLayout> st, tr, de, hint;
        float stH, trH, deH, hintH, meterH, H;
    };
    std::vector<Prepared> prep;
    float total = 0;
    for (Card* c : order) {
        Prepared p{};
        p.c = c;
        std::wstring status = c->status;
        if (c->messages > 1 && c->id > 0) status += L"  -  " + std::to_wstring(c->messages) + L" messages";
        p.st = layout(status, d2d_->status_fmt.Get(), 24.f * s);
        p.tr = layout(c->transcript, d2d_->body_fmt.Get(), 40.f * s);
        p.de = layout(c->detail, d2d_->detail_fmt.Get(), 92.f * s);
        bool sel = c->id > 0 && c->id == selected_;
        if (sel) p.hint = layout(L"Selected - hold the record button to reply", d2d_->detail_fmt.Get(), 20.f * s);
        p.stH = std::max(height(p.st.Get()), 18.f * s);
        p.trH = height(p.tr.Get());
        p.deH = height(p.de.Get());
        p.hintH = height(p.hint.Get());
        p.meterH = c->kind == HudKind::Listening || c->kind == HudKind::Dictating ? 26.f * s : 0.f;
        p.H = pad + p.stH + (p.trH ? gap + p.trH : 0) + (p.deH ? gap + p.deH : 0) + (p.meterH ? gap + p.meterH : 0) + (p.hintH ? gap + p.hintH : 0) + pad;
        total += p.H + card_gap;
        prep.push_back(std::move(p));
    }
    float chip_h = hidden ? 22.f * s : 0.f;
    total += chip_h ? chip_h + card_gap : 0;
    total -= card_gap;

    int w = (int)std::ceil(W), h = (int)std::ceil(total);
    if (!ensure_surface(w, h)) return;

    RECT rc{0, 0, w, h};
    if (FAILED(d2d_->rt->BindDC(mem_dc_, &rc))) { recover_target(); return; }
    d2d_->rt->BeginDraw();
    d2d_->rt->Clear(ui::col(0, 0.f));
    auto& br = d2d_->brush;
    auto rgb = [&](unsigned c, float a = 1.f) { return ui::col(c, a); };
    hits_.clear();

    float y = 0;
    if (hidden) {
        std::wstring chip = std::to_wstring(hidden) + L" older conversation" + (hidden > 1 ? L"s" : L"") + L" hidden - dismiss some to see them";
        ComPtr<IDWriteTextLayout> l;
        d2d_->dwrite->CreateTextLayout(chip.c_str(), (UINT32)chip.size(), d2d_->detail_fmt.Get(), W - 2 * pad, chip_h, l.GetAddressOf());
        br->SetColor(rgb(pal.sub));
        if (l) d2d_->rt->DrawTextLayout(D2D1::Point2F(pad, y + 2 * s), l.Get(), br.Get());
        y += chip_h + card_gap;
    }

    ULONGLONG now = GetTickCount64();
    for (auto& p : prep) {
        Card* c = p.c;
        bool sel = c->id > 0 && c->id == selected_;
        bool hov = hover_card_ == c->id && c->id > 0;
        D2D1_RECT_F card = D2D1::RectF(1, y + 1, W - 1, y + p.H - 1);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(card, 14.f * s, 14.f * s);
        br->SetColor(rgb(hov || sel ? pal.hover_fill : pal.card, (float)opacity_));
        d2d_->rt->FillRoundedRectangle(rr, br.Get());
        if (sel) { br->SetColor(rgb(pal.accent)); d2d_->rt->DrawRoundedRectangle(rr, br.Get(), 1.8f * s); }
        else { br->SetColor(rgb(pal.border)); d2d_->rt->DrawRoundedRectangle(rr, br.Get(), 1.f); }

        // status dot (pulses while working)
        ULONGLONG t = now - c->shown_at;
        float pulse = is_animated(c->kind) ? 0.75f + 0.25f * std::sin(t / 140.f) : 1.f;
        D2D1_COLOR_F ac = accent_for(c->kind);
        float dy = y + pad + p.stH / 2;
        br->SetColor(D2D1::ColorF(ac.r, ac.g, ac.b, 0.25f * pulse));
        d2d_->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 5 * s, dy), 9 * s * pulse, 9 * s * pulse), br.Get());
        br->SetColor(ac);
        d2d_->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 5 * s, dy), 5 * s, 5 * s), br.Get());

        float x = pad + 14 * s, yy = y + pad;
        if (p.st) { br->SetColor(rgb(pal.text)); d2d_->rt->DrawTextLayout(D2D1::Point2F(x, yy), p.st.Get(), br.Get()); yy += p.stH; }
        if (p.tr) { yy += gap; br->SetColor(rgb(pal.text, 0.96f)); d2d_->rt->DrawTextLayout(D2D1::Point2F(x, yy), p.tr.Get(), br.Get()); yy += p.trH; }
        if (p.de) { yy += gap; br->SetColor(rgb(pal.sub)); d2d_->rt->DrawTextLayout(D2D1::Point2F(x, yy), p.de.Get(), br.Get()); yy += p.deH; }
        if (p.hint) { yy += gap; br->SetColor(rgb(pal.accent)); d2d_->rt->DrawTextLayout(D2D1::Point2F(x, yy), p.hint.Get(), br.Get()); yy += p.hintH; }
        if (p.meterH > 0) {
            yy += gap;
            const int N = 24;
            float bw = (W - 2 * pad) / N, base = yy + p.meterH;
            for (int i = 0; i < N; ++i) {
                float v = std::clamp(bars_[i], 0.f, 1.f);
                float bh = std::max(3.f * s, v * p.meterH);
                br->SetColor(D2D1::ColorF(ac.r, ac.g, ac.b, 0.35f + 0.65f * v));
                d2d_->rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(pad + i * bw + 1.5f * s, base - bh, pad + (i + 1) * bw - 1.5f * s, base), 2 * s, 2 * s), br.Get());
            }
        }

        // dismiss button (not on the live listening card)
        RECT close{0, 0, 0, 0};
        if (c->kind != HudKind::Listening && c->kind != HudKind::Dictating) {
            float cs = 24.f * s, cx = W - 10 * s - cs / 2, cy = y + 10 * s + cs / 2;
            close = RECT{(LONG)(cx - cs / 2), (LONG)(cy - cs / 2), (LONG)(cx + cs / 2), (LONG)(cy + cs / 2)};
            bool ch = hover_close_ == c->id;
            if (ch) { br->SetColor(rgb(pal.border)); d2d_->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), cs / 2, cs / 2), br.Get()); }
            br->SetColor(rgb(ch ? pal.text : pal.sub));
            float a = 4.2f * s;
            d2d_->rt->DrawLine(D2D1::Point2F(cx - a, cy - a), D2D1::Point2F(cx + a, cy + a), br.Get(), 1.6f * s);
            d2d_->rt->DrawLine(D2D1::Point2F(cx - a, cy + a), D2D1::Point2F(cx + a, cy - a), br.Get(), 1.6f * s);
        }
        hits_.push_back({c->id, RECT{0, (LONG)y, (LONG)W, (LONG)(y + p.H)}, close});
        y += p.H + card_gap;
    }
    if (FAILED(d2d_->rt->EndDraw())) { recover_target(); return; }

    // position on the chosen monitor (default: the main one), above the taskbar
    HMONITOR mon = monitor_ == "active" ? MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY)
                                        : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    int margin = (int)(16 * s);
    POINT pos{corner_ == "bottom_left" ? mi.rcWork.left + margin : mi.rcWork.right - w - margin, mi.rcWork.bottom - h - margin};
    SIZE size{w, h};
    POINT src{0, 0};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC screen = GetDC(nullptr);
    UpdateLayeredWindow(hwnd_, screen, &pos, &size, mem_dc_, &src, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
}

}  // namespace vc
