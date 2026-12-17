#pragma once
// Qt theme for the macOS/Linux front end. Colours match src/ui/theme.cpp (Windows) 1:1; A10's Settings window and the
// HUD/dialogs all read palettes from here. Palette values are stored as 0xRRGGBB like ui::Palette.
#include <QColor>
#include <QString>

#include <string>

namespace vc::qt {

// One palette colour: 0xRRGGBB like ui::Palette. Converts implicitly to unsigned (color()/hex_color()) and exposes
// name()/"#rrggbb" for stylesheets (A10's pages and tests expect qt::Theme with these helpers).
struct ThemeColor {
    unsigned rgb = 0;
    constexpr ThemeColor() = default;
    constexpr ThemeColor(unsigned v) : rgb(v & 0xFFFFFFu) {}
    constexpr operator unsigned() const { return rgb; }
    QString name() const { return QColor::fromRgb(0xFF000000u | rgb).name(); }
    ThemeColor& operator=(const QColor& c) {
        rgb = c.rgb() & 0xFFFFFFu;
        return *this;
    }
};

struct Palette {
    ThemeColor bg, card, border, text, sub, accent, accent_hover, accent_text, input_bg, input_border, track, ok, danger,
        hover_fill, disabled;
};

// A10 calls the palette "Theme"; both names refer to the same type.
using Theme = Palette;

constexpr Palette kLightPalette{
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

constexpr Palette kDarkPalette{
    0x0F1115, 0x171A20, 0x2A2F3A, 0xECEFF5, 0x98A1B3, 0x5B8CFF, 0x7AA2FF, 0x0B1020,
    0x0E1014, 0x353B48, 0x262B35, 0x3DD68C, 0xFF6B6B, 0x20242C, 0x586072,
};

// mode: "system" (follow the OS colour scheme), "light" or "dark". Any other value falls back to "system".
// When a QApplication exists, also applies the palette + stylesheet to it immediately.
void set_mode(const std::string& mode);
const std::string& mode();
bool is_dark();  // resolved (system -> colour scheme from QStyleHints::colorScheme() on Qt 6.5+, palette fallback)
const Palette& palette();

// A10 name for the active palette (defined in theme.cpp so tests can stub it).
const Theme& theme();

// QColor from a 0xRRGGBB palette value, optional alpha 0..1.
QColor color(unsigned rgb, float alpha = 1.0f);
// "#rrggbb" (lower-case) for stylesheets / QSS.
QString hex_color(unsigned rgb);
// Global app stylesheet built from the active palette (dialogs, buttons, inputs, lists, menus, progress bars).
QString style_sheet();

}  // namespace vc::qt
