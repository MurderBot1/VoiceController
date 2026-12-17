#pragma once
#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <string>

namespace vc::ui {

// ---- Theme ----------------------------------------------------------------------------------------
struct Palette {
    unsigned bg, card, border, text, sub, accent, accent_hover, accent_text, input_bg, input_border, track, ok, danger, hover_fill, disabled;
};

// mode: "system" (follow Windows), "light" or "dark".
void set_mode(const std::string& mode);
const std::string& mode();
bool is_dark();                 // resolved (system -> Windows app theme)
const Palette& palette();
// Dark/light title bar for a top-level window + matching popup menus (tray menu, dropdowns).
void apply_window_theme(HWND hwnd);
HBRUSH brush_bg();              // cached solid brushes for WM_CTLCOLOR*
HBRUSH brush_input();
HBRUSH brush_card();

inline D2D1_COLOR_F col(unsigned rgb, float a = 1.f) {
    return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.f, ((rgb >> 8) & 0xFF) / 255.f, (rgb & 0xFF) / 255.f, a);
}
inline COLORREF colorref(unsigned rgb) { return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF); }

// ---- Direct2D / DirectWrite canvas ------------------------------------------------------------------
enum class Style { Title, Subtitle, H2, Label, Body, Small, Bold, Button };
enum class Align { Left, Center, Right };

class Canvas {
public:
    bool init(float scale);
    float s() const { return scale_; }
    // Starts drawing into `dc` over `rc` (rc is in DC coordinates). Always pair with end().
    bool begin(HDC dc, const RECT& rc);
    void end();
    void clear(D2D1_COLOR_F c);
    void fill_round(const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c);
    void stroke_round(const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c, float width = 1.f);
    void fill_ellipse(float cx, float cy, float rx, float ry, D2D1_COLOR_F c);
    void line(float x1, float y1, float x2, float y2, D2D1_COLOR_F c, float w);
    void text(const std::wstring& t, const D2D1_RECT_F& r, Style st, D2D1_COLOR_F c, Align a = Align::Left, bool vcenter = false,
              bool wrap = false);
    float text_height(const std::wstring& t, Style st, float width);
    HFONT gdi_font(Style st) const;  // matching GDI font for native controls (caller owns)

private:
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> rt_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt_[8];
    float scale_ = 1.f;
};

// ---- Owner-drawn buttons ---------------------------------------------------------------------------
enum class BtnKind { Primary, Secondary, Dropdown, Segment, Chevron, Toggle, Nav };

struct BtnInfo {
    BtnKind kind = BtnKind::Secondary;
    std::wstring text;       // button caption / dropdown current value / toggle label
    bool selected = false;   // Segment: selected; Toggle: on
    unsigned surface = 0;    // colour behind the control (card or window bg)
    int icon = 0;            // Nav: 0 settings, 1 skills, 2 conversations
};

void enable_hover(HWND h);       // subclass a button to track mouse hover
bool is_hovered(HWND h);
void draw_button(Canvas& cv, const DRAWITEMSTRUCT& di, const BtnInfo& info);

}  // namespace vc::ui
