// Offscreen tests for the Qt theme palettes (must match src/ui/theme.cpp on Windows).
#include "qt/theme.h"
#include "test.h"

using namespace vc::qt;

TEST(qt_theme_palette_values) {
    set_mode("light");
    CHECK(mode() == "light");
    CHECK(!is_dark());
    CHECK(palette().bg == kLightPalette.bg);
    CHECK(palette().bg == 0xF3F4F7u);
    CHECK(palette().card == 0xFFFFFFu);
    CHECK(palette().text == 0x141824u);
    CHECK(palette().sub == 0x677084u);
    CHECK(palette().accent == 0x3D6DF2u);
    CHECK(palette().accent_hover == 0x2D58D6u);
    CHECK(palette().ok == 0x1F9D5Bu);
    CHECK(palette().danger == 0xD64545u);
    CHECK(&theme() == &palette());  // A10 alias for the active palette

    set_mode("dark");
    CHECK(mode() == "dark");
    CHECK(is_dark());
    CHECK(palette().bg == 0x0F1115u);
    CHECK(palette().card == 0x171A20u);
    CHECK(palette().text == 0xECEFF5u);
    CHECK(palette().danger == 0xFF6B6Bu);

    // Unknown modes fall back to "system".
    set_mode("blue");
    CHECK(mode() == "system");
    set_mode("light");
}

TEST(qt_theme_colors_and_stylesheet) {
    CHECK(hex_color(0xAB12CD) == QStringLiteral("#ab12cd"));
    const QColor c = color(0x112233, 0.5f);
    CHECK(c.red() == 0x11);
    CHECK(c.green() == 0x22);
    CHECK(c.blue() == 0x33);
    CHECK(c.alpha() > 120 && c.alpha() < 136);

    set_mode("light");
    const QString light = style_sheet();
    CHECK(light.contains(QStringLiteral("#3d6df2")));
    CHECK(light.contains(QStringLiteral("vcPrimary")));
    CHECK(light.contains(QStringLiteral("vcCard")));

    set_mode("dark");
    const QString dark = style_sheet();
    CHECK(dark.contains(QStringLiteral("#0f1115")));
    CHECK(dark != light);
    set_mode("light");
}
