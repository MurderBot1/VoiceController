#pragma once
// Bottom-corner always-on-top HUD card stack for macOS/Linux, matching src/ui/overlay.cpp (Windows):
// conversation cards, live "Listening..." card with a 24-bar mic meter, transient toasts, selection outline + reply
// hint, 1 h idle expiry, pulsing status dot, hover states and a click-through input mask (only the cards accept input).
// All methods must be called on the UI thread.
#include <QColor>
#include <QFont>
#include <QRect>
#include <QRegion>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "core/frontend.h"

class QTimer;

namespace vc::qt {

class HudOverlay : public QWidget {
    Q_OBJECT
public:
    static constexpr int kToastId = -1;   // transient system notices (replaced in place, auto-hide)
    static constexpr int kListenId = -2;  // the live "Listening..." card
    static constexpr long long kHourMs = 60LL * 60 * 1000;
    static constexpr int kMaxVisibleCards = 6;
    static constexpr int kWidth = 380;
    static constexpr int kPad = 16;
    static constexpr int kGap = 6;
    static constexpr int kCardGap = 10;
    static constexpr int kHiddenChipHeight = 22;

    explicit HudOverlay(QWidget* parent = nullptr);
    ~HudOverlay() override;

    // monitor: "primary" (default) or "active" (monitor of the foreground window / cursor).
    void configure(const std::string& corner, double opacity, const std::string& monitor = "primary");
    void set_level_source(std::function<float()> f);
    // Called when the dismiss button is clicked, when a card expires (id > 0) or when a conversation card is clicked.
    void set_handlers(std::function<void(int)> on_dismiss, std::function<void(int)> on_select);

    // Conversation card. ttl_ms: inactivity time after which the card expires (0 = never). Updating keeps the place and
    // shown_at of an existing card.
    void show_card(int id, core::CardKind kind, const std::string& status, const std::string& transcript = "",
                   const std::string& detail = "", long long ttl_ms = kHourMs, int message_count = 1);
    void remove_card(int id);
    bool has_card(int id) const;

    // Toast / listening helpers (parity with Overlay::show / hide).
    void show_notice(int id, core::CardKind kind, const std::string& status, const std::string& transcript = "",
                     const std::string& detail = "", double autohide_seconds = 0);
    void hide_notice(int id);

    void set_selected(int id);  // 0 = none
    int selected() const { return selected_; }
    void refresh_theme();       // re-read palette/fonts after a theme change

    // ---- Introspection (used by the offscreen tests)
    int visible_count() const { return static_cast<int>(prep_.size()); }
    int hidden_count() const { return hidden_; }
    int card_count() const { return static_cast<int>(cards_.size()); }
    QRect card_rect(int id) const;
    QRect close_rect(int id) const;
    QRegion input_region() const;
    bool shows_selected_hint(int id) const;
    bool is_animated() const;
    std::vector<float> meter_bars() const { return std::vector<float>(bars_, bars_ + sizeof(bars_) / sizeof(bars_[0])); }
    void set_clock_for_tests(std::function<long long()> now_ms);  // milliseconds; call before adding cards
    void tick_now();  // runs expiry + meter polling + animation repaint immediately (normally driven by the timer)

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    struct Card {
        int id = 0;
        core::CardKind kind = core::CardKind::Info;
        QString status, transcript, detail;
        long long expires = 0;    // 0 = never
        long long shown_at = 0;
        int messages = 1;
    };
    struct Block {
        QStringList lines;
        QFont font;
        QColor color;
        qreal line_h = 0;
        qreal height() const { return lines.isEmpty() ? 0.0 : lines.size() * line_h; }
    };
    struct Prepared {
        int id = 0;
        core::CardKind kind = core::CardKind::Info;
        bool selected = false;
        long long shown_at = 0;
        qreal y = 0, h = 0, st_h = 18, meter_h = 0;
        Block status, transcript, detail, hint;
    };
    struct Hit {
        int id = 0;
        QRect card;
        QRect close;
    };

    long long now_ms() const;
    Card* find(int id);
    const Card* find(int id) const;
    void relayout();
    void update_timer();
    void position_on_screen();
    void apply_input_mask();

    std::vector<Card> cards_;
    std::vector<Prepared> prep_;
    std::vector<Hit> hits_;
    int hidden_ = 0;
    qreal total_h_ = 0;

    std::string corner_ = "bottom_right";
    std::string monitor_ = "primary";
    double opacity_ = 0.92;
    float bars_[24] = {};
    std::function<float()> level_src_;
    std::function<void(int)> on_dismiss_, on_select_;
    std::function<long long()> clock_;
    QTimer* timer_ = nullptr;
    int selected_ = 0;
    int hover_close_ = 0, hover_card_ = 0;
    bool hand_cursor_ = false;
};

}  // namespace vc::qt
