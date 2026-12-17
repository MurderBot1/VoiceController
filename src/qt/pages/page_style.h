#pragma once
// Shared QSS for the Settings window pages (A10). The only place in A10 that reads A09's qt::theme():
// expects `const qt::Theme& qt::theme()` with the same field names as the Windows Palette (src/ui/theme.h).
#include <QColor>
#include <QString>
#include <QWidget>

#include "qt/theme.h"

namespace vc::qt::style {

struct Colors {
    QColor bg, card, border, text, sub, accent, accent_hover, accent_text, input_bg, input_border, track, ok, danger,
        hover_fill, disabled;
};

inline QColor from_rgb(unsigned rgb) { return QColor::fromRgb(0xFF000000u | (rgb & 0xFFFFFFu)); }

inline Colors colors() {
    const auto& t = qt::theme();
    return {from_rgb(t.bg),       from_rgb(t.card),      from_rgb(t.border),    from_rgb(t.text),
            from_rgb(t.sub),      from_rgb(t.accent),    from_rgb(t.accent_hover), from_rgb(t.accent_text),
            from_rgb(t.input_bg), from_rgb(t.input_border), from_rgb(t.track), from_rgb(t.ok),
            from_rgb(t.danger),   from_rgb(t.hover_fill), from_rgb(t.disabled)};
}

inline QString hex(const QColor& c) { return c.name(); }

inline QString sheet() {
    const Colors c = colors();
    const QString BG = hex(c.bg), CARD = hex(c.card), BORDER = hex(c.border), TEXT = hex(c.text), SUB = hex(c.sub);
    const QString ACCENT = hex(c.accent), ACCENT_HOVER = hex(c.accent_hover), ACCENT_TEXT = hex(c.accent_text);
    const QString INPUT_BG = hex(c.input_bg), INPUT_BORDER = hex(c.input_border), TRACK = hex(c.track);
    const QString OK = hex(c.ok), DANGER = hex(c.danger), HOVER = hex(c.hover_fill), DISABLED = hex(c.disabled);
    QString s;
    s += "QDialog#settingsWindow, QWidget#settingsWindow { background: " + BG + "; }";
    s += "QWidget#generalPage, QWidget#skillsPage, QWidget#conversationsPage { background: " + BG + "; }";
    s += "QScrollArea { background: transparent; border: none; }";
    s += "QWidget#pageContent { background: transparent; }";
    s += "QWidget#pageContent QWidget { background: transparent; }";
    s += "QLabel { background: transparent; color: " + TEXT + "; }";
    s += "QLabel#pageTitle { font-size: 22px; font-weight: 600; }";
    s += "QLabel#pageSubtitle { color: " + SUB + "; font-size: 13px; }";
    s += "QLabel#cardTitle { font-size: 15px; font-weight: 600; }";
    s += "QLabel#hint, QLabel#subLabel, QLabel#fieldLabel { color: " + SUB + "; }";
    s += "QLabel#fieldLabel { font-size: 12px; }";
    s += "QLabel#hint { font-size: 12px; }";
    s += "QLabel#error { color: " + DANGER + "; }";
    s += "QLabel#ok { color: " + OK + "; }";
    s += "QLabel#testStatus { color: " + SUB + "; font-size: 12px; }";
    s += "QLabel#testStatus[state=\"ok\"] { color: " + OK + "; }";
    s += "QLabel#testStatus[state=\"error\"] { color: " + DANGER + "; }";
    s += "QLabel#skStatus { color: " + SUB + "; font-size: 12px; }";
    s += "QLabel#skStatus[state=\"ok\"] { color: " + OK + "; }";
    s += "QLabel#skStatus[state=\"error\"] { color: " + DANGER + "; }";
    s += "QLabel#warn { color: " + DANGER + "; font-size: 12px; }";
    s += "QLabel#permission { color: " + DANGER + "; font-size: 12px; }";
    s += "QLabel#brand { font-size: 15px; font-weight: 600; }";
    s += "QLabel#brandDot { color: " + ACCENT + "; font-size: 20px; }";
    s += "QLabel#version { color: " + SUB + "; font-size: 11px; }";
    s += "QFrame#sidebar { background: " + CARD + "; border: none; border-right: 1px solid " + BORDER + "; }";
    s += "QFrame#sidebar QWidget { background: transparent; }";
    s += "QFrame#card { background: " + CARD + "; border: 1px solid " + BORDER + "; border-radius: 14px; }";
    s += "QFrame#card QWidget { background: transparent; }";
    s += "QFrame#bindingChip { background: " + INPUT_BG + "; border: 1px solid " + INPUT_BORDER +
         "; border-radius: 12px; }";
    s += "QFrame#bindingChip QLabel { color: " + TEXT + "; }";
    s += "QLabel#chipLabel { padding: 2px 4px; }";
    s += "QToolButton#chipRemove { border: none; background: transparent; color: " + SUB +
         "; font-weight: bold; font-size: 14px; padding: 0 4px; }";
    s += "QToolButton#chipRemove:hover { color: " + DANGER + "; }";
    s += "QToolButton#modelMenu { background: " + INPUT_BG + "; border: 1px solid " + INPUT_BORDER +
         "; border-radius: 9px; color: " + TEXT + "; padding: 4px; }";
    s += "QToolButton#modelMenu:hover { background: " + HOVER + "; }";
    s += "QPushButton#primary { background: " + ACCENT + "; color: " + ACCENT_TEXT +
         "; border: none; border-radius: 9px; padding: 9px 18px; font-weight: 600; }";
    s += "QPushButton#primary:hover { background: " + ACCENT_HOVER + "; }";
    s += "QPushButton#primary:disabled { background: " + TRACK + "; color: " + DISABLED + "; }";
    s += "QPushButton#secondary { background: " + INPUT_BG + "; color: " + TEXT + "; border: 1px solid " +
         INPUT_BORDER + "; border-radius: 9px; padding: 8px 14px; }";
    s += "QPushButton#secondary:hover { background: " + HOVER + "; }";
    s += "QPushButton#secondary:disabled { color: " + DISABLED + "; }";
    s += "QPushButton#nav { text-align: left; padding: 10px 14px; border: none; border-radius: 9px; background: "
         "transparent; color: " + TEXT + "; font-size: 14px; }";
    s += "QPushButton#nav:hover { background: " + HOVER + "; }";
    s += "QPushButton#nav:checked { background: " + ACCENT + "; color: " + ACCENT_TEXT + "; font-weight: 600; }";
    s += "QPushButton#segment { background: " + INPUT_BG + "; color: " + TEXT + "; border: 1px solid " + INPUT_BORDER +
         "; border-radius: 8px; padding: 5px 8px; font-size: 12px; }";
    s += "QPushButton#segment:checked { background: " + ACCENT + "; color: " + ACCENT_TEXT + "; border-color: " +
         ACCENT + "; }";
    s += "QLineEdit, QPlainTextEdit, QComboBox, QListWidget { background: " + INPUT_BG + "; color: " + TEXT +
         "; border: 1px solid " + INPUT_BORDER +
         "; border-radius: 9px; padding: 6px 10px; selection-background-color: " + ACCENT +
         "; selection-color: " + ACCENT_TEXT + "; }";
    s += "QLineEdit:focus, QPlainTextEdit:focus, QComboBox:focus, QListWidget:focus { border: 1.5px solid " + ACCENT +
         "; }";
    s += "QLineEdit:disabled, QPlainTextEdit:disabled, QComboBox:disabled, QListWidget:disabled { color: " +
         DISABLED + "; }";
    s += "QComboBox::drop-down { border: none; width: 24px; }";
    s += "QComboBox QAbstractItemView { background: " + CARD + "; color: " + TEXT +
         "; border: 1px solid " + BORDER + "; selection-background-color: " + ACCENT + "; selection-color: " +
         ACCENT_TEXT + "; }";
    s += "QListWidget { padding: 4px; outline: none; }";
    s += "QListWidget::item { border: 1px solid " + INPUT_BORDER + "; border-radius: 10px; margin: 2px 0; padding: 6px; "
         "background: " + INPUT_BG + "; color: " + TEXT + "; }";
    s += "QListWidget::item:hover { background: " + HOVER + "; }";
    s += "QListWidget::item:selected { border: 1.6px solid " + ACCENT + "; background: " + HOVER + "; }";
    s += "QCheckBox { color: " + TEXT + "; spacing: 8px; }";
    s += "QCheckBox::indicator { width: 16px; height: 16px; border-radius: 4px; border: 1px solid " + INPUT_BORDER +
         "; background: " + INPUT_BG + "; }";
    s += "QCheckBox::indicator:checked { background: " + ACCENT + "; border-color: " + ACCENT + "; }";
    s += "QProgressBar { background: " + TRACK +
         "; border: none; border-radius: 3px; min-height: 6px; max-height: 6px; text-align: center; }";
    s += "QProgressBar::chunk { background: " + ACCENT + "; border-radius: 3px; }";
    s += "QLabel#convDot { min-width: 10px; max-width: 10px; min-height: 10px; max-height: 10px; border-radius: 5px; }";
    s += "QLabel#convDot[ok=\"true\"] { background: " + OK + "; }";
    s += "QLabel#convDot[ok=\"false\"] { background: " + DANGER + "; }";
    s += "QLabel#convTranscript { font-weight: 600; }";
    s += "QLabel#convSub { color: " + SUB + "; font-size: 12px; }";
    s += "QLabel#convMeta { color: " + SUB + "; font-size: 12px; }";
    s += "QLabel#convMeta[state=\"error\"] { color: " + DANGER + "; }";
    s += "QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }";
    s += "QScrollBar::handle:vertical { background: " + INPUT_BORDER + "; border-radius: 5px; min-height: 24px; }";
    s += "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }";
    s += "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }";
    return s;
}

inline void apply(QWidget* w) { w->setStyleSheet(sheet()); }

}  // namespace vc::qt::style
