#include "qt/theme.h"

#include <QApplication>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QPalette>
#include <QStyleHints>

#include <algorithm>
#include <cstdio>

namespace vc::qt {
namespace {

std::string g_mode = "system";

std::string hex_std(unsigned rgb) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%06x", rgb & 0xFFFFFFu);
    return buf;
}

bool system_dark() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (QGuiApplication* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        if (QStyleHints* hints = app->styleHints()) {
            const Qt::ColorScheme scheme = hints->colorScheme();
            if (scheme == Qt::ColorScheme::Dark) return true;
            if (scheme == Qt::ColorScheme::Light) return false;
        }
    }
#else
    (void)0;
#endif
    // Qt < 6.5 (or an unknown scheme): derive from the platform palette's window colour.
    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        const QColor w = QGuiApplication::palette().color(QPalette::Window);
        if (w.isValid()) return w.lightness() < 128;
    }
    return false;
}

QPalette application_palette(const Palette& p) {
    QPalette qp;
    qp.setColor(QPalette::Window, color(p.bg));
    qp.setColor(QPalette::WindowText, color(p.text));
    qp.setColor(QPalette::Base, color(p.input_bg));
    qp.setColor(QPalette::AlternateBase, color(p.card));
    qp.setColor(QPalette::Text, color(p.text));
    qp.setColor(QPalette::PlaceholderText, color(p.sub));
    qp.setColor(QPalette::Button, color(p.card));
    qp.setColor(QPalette::ButtonText, color(p.text));
    qp.setColor(QPalette::BrightText, color(p.accent_text));
    qp.setColor(QPalette::Highlight, color(p.accent));
    qp.setColor(QPalette::HighlightedText, color(p.accent_text));
    qp.setColor(QPalette::ToolTipBase, color(p.card));
    qp.setColor(QPalette::ToolTipText, color(p.text));
    qp.setColor(QPalette::Light, color(p.card));
    qp.setColor(QPalette::Midlight, color(p.hover_fill));
    qp.setColor(QPalette::Mid, color(p.border));
    qp.setColor(QPalette::Dark, color(p.input_border));
    qp.setColor(QPalette::Shadow, color(p.disabled));
    qp.setColor(QPalette::Link, color(p.accent));
    qp.setColor(QPalette::LinkVisited, color(p.accent_hover));
    qp.setColor(QPalette::Disabled, QPalette::Text, color(p.disabled));
    qp.setColor(QPalette::Disabled, QPalette::ButtonText, color(p.disabled));
    qp.setColor(QPalette::Disabled, QPalette::WindowText, color(p.disabled));
    return qp;
}

void apply_to_application() {
    QApplication* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    if (!app) return;
    const Palette& p = palette();
    app->setPalette(application_palette(p));
    app->setStyleSheet(style_sheet());
}

}  // namespace

void set_mode(const std::string& m) {
    g_mode = (m == "light" || m == "dark") ? m : "system";
    apply_to_application();
}

const std::string& mode() { return g_mode; }

bool is_dark() { return g_mode == "dark" || (g_mode == "system" && system_dark()); }

const Palette& palette() { return is_dark() ? kDarkPalette : kLightPalette; }
const Theme& theme() { return palette(); }

QColor color(unsigned rgb, float alpha) {
    const float a = std::clamp(alpha, 0.0f, 1.0f);
    return QColor((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, int(a * 255.0f + 0.5f));
}

QString hex_color(unsigned rgb) { return QString::fromStdString(hex_std(rgb)); }

QString style_sheet() {
    const Palette& p = palette();
    const std::string bg = hex_std(p.bg), card = hex_std(p.card), border = hex_std(p.border);
    const std::string text = hex_std(p.text), sub = hex_std(p.sub), accent = hex_std(p.accent);
    const std::string accent_hover = hex_std(p.accent_hover), accent_text = hex_std(p.accent_text);
    const std::string input_bg = hex_std(p.input_bg), input_border = hex_std(p.input_border);
    const std::string track = hex_std(p.track), danger = hex_std(p.danger), disabled = hex_std(p.disabled);
    const std::string hover_fill = hex_std(p.hover_fill);

    std::string css;
    css += "QDialog, QMainWindow, QMessageBox { background-color: " + bg + "; color: " + text + "; }";
    css += "QLabel { color: " + text + "; background: transparent; }";
    css += "QLabel[vcRole=\"sub\"] { color: " + sub + "; }";
    css += "QLabel[vcRole=\"danger\"] { color: " + danger + "; }";
    css += "QFrame[vcCard=\"true\"], QGroupBox { background-color: " + card + "; border: 1px solid " + border +
           "; border-radius: 14px; }";
    css += "QGroupBox { margin-top: 12px; padding: 12px; }";
    css += "QGroupBox::title { subcontrol-origin: margin; left: 14px; padding: 0 4px; color: " + sub + "; }";

    css += "QPushButton { background-color: " + card + "; color: " + text + "; border: 1px solid " + input_border +
           "; border-radius: 9px; padding: 7px 14px; }";
    css += "QPushButton:hover { border-color: " + accent + "; background-color: " + hover_fill + "; }";
    css += "QPushButton:pressed { background-color: " + hover_fill + "; }";
    css += "QPushButton:disabled { color: " + disabled + "; }";
    css += "QPushButton[vcPrimary=\"true\"] { background-color: " + accent + "; color: " + accent_text +
           "; border: none; }";
    css += "QPushButton[vcPrimary=\"true\"]:hover { background-color: " + accent_hover + "; border: none; }";
    css += "QPushButton[vcPrimary=\"true\"]:disabled { background-color: " + disabled + "; color: " + accent_text + "; }";

    css += "QLineEdit, QTextEdit, QPlainTextEdit, QComboBox, QSpinBox, QDoubleSpinBox { background-color: " + input_bg +
           "; color: " + text + "; border: 1px solid " + input_border + "; border-radius: 9px; padding: 6px 10px; "
           "selection-background-color: " + accent + "; selection-color: " + accent_text + "; }";
    css += "QLineEdit:focus, QTextEdit:focus, QPlainTextEdit:focus, QComboBox:focus, QSpinBox:focus, "
           "QDoubleSpinBox:focus { border-color: " + accent + "; }";
    css += "QComboBox QAbstractItemView { background-color: " + card + "; color: " + text + "; border: 1px solid " +
           border + "; selection-background-color: " + accent + "; selection-color: " + accent_text + "; }";
    css += "QCheckBox, QRadioButton { color: " + text + "; spacing: 8px; }";
    css += "QListWidget, QTreeWidget, QTableWidget, QListView, QTreeView, QTableView { background-color: " + card +
           "; color: " + text + "; border: 1px solid " + border + "; border-radius: 10px; }";
    css += "QListWidget::item, QTreeView::item, QListView::item { padding: 6px 8px; border-radius: 6px; }";
    css += "QListWidget::item:selected, QTreeView::item:selected, QListView::item:selected { background-color: " +
           accent + "; color: " + accent_text + "; }";
    css += "QListWidget::item:hover, QTreeView::item:hover, QListView::item:hover { background-color: " + hover_fill + "; }";
    css += "QProgressBar { background-color: " + track + "; border: none; border-radius: 5px; height: 10px; "
           "color: transparent; }";
    css += "QProgressBar::chunk { background-color: " + accent + "; border-radius: 5px; }";
    css += "QSlider::groove:horizontal { height: 4px; background: " + track + "; border-radius: 2px; }";
    css += "QSlider::handle:horizontal { background: " + accent + "; width: 14px; margin: -5px 0; border-radius: 7px; }";
    css += "QScrollArea, QStackedWidget { background: transparent; border: none; }";
    css += "QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }";
    css += "QScrollBar::handle:vertical { background: " + input_border + "; border-radius: 5px; min-height: 24px; }";
    css += "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }";
    css += "QMenu { background-color: " + card + "; color: " + text + "; border: 1px solid " + border +
           "; border-radius: 8px; padding: 4px; }";
    css += "QMenu::item { padding: 6px 18px; border-radius: 6px; }";
    css += "QMenu::item:selected { background-color: " + accent + "; color: " + accent_text + "; }";
    css += "QMenu::item:disabled { color: " + sub + "; }";
    css += "QMenu::separator { height: 1px; background: " + border + "; margin: 4px 8px; }";
    css += "QToolTip { background-color: " + card + "; color: " + text + "; border: 1px solid " + border + "; padding: 4px; }";
    return QString::fromStdString(css);
}

}  // namespace vc::qt
