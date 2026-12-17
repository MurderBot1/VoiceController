// Offscreen tests for the HUD card stack (layout metrics, click-through mask, selection, dismiss, toast expiry).
#include <QApplication>
#include <QMouseEvent>
#include <QPoint>

#include <cmath>

#include "qt/hud_overlay.h"
#include "test.h"

using namespace vc::qt;

namespace {

void send_click(QWidget* w, const QPoint& pos) {
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(pos), QPointF(pos), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(pos), QPointF(pos), Qt::LeftButton, Qt::LeftButton,
                        Qt::NoModifier);
    QApplication::sendEvent(w, &press);
    QApplication::sendEvent(w, &release);
}

}  // namespace

TEST(hud_layout_metrics_and_overflow) {
    HudOverlay hud;
    hud.show_card(1, vc::core::CardKind::Done, "Done", "hello world", "reply text");
    CHECK(hud.card_count() == 1);
    CHECK(hud.visible_count() == 1);
    CHECK(hud.hidden_count() == 0);
    CHECK(!hud.is_animated());

    const QRect r = hud.card_rect(1);
    CHECK(!r.isEmpty());
    CHECK(r.width() == HudOverlay::kWidth);
    CHECK(r.height() > 40);
    const QRect close = hud.close_rect(1);
    CHECK(!close.isEmpty());
    CHECK(close.right() <= HudOverlay::kWidth);
    CHECK(r.contains(close.center()));
    CHECK(hud.input_region().contains(r.center()));
    CHECK(!hud.input_region().contains(QPoint(2, hud.height() + 100)));

    // Selected card shows the reply hint; deselecting removes it.
    CHECK(!hud.shows_selected_hint(1));
    hud.set_selected(1);
    CHECK(hud.selected() == 1);
    CHECK(hud.shows_selected_hint(1));
    hud.set_selected(0);
    CHECK(hud.selected() == 0);
    CHECK(!hud.shows_selected_hint(1));

    // Thinking cards animate (pulsing dot -> fast repaint timer).
    hud.show_card(2, vc::core::CardKind::Thinking, "Thinking...", "question");
    CHECK(hud.is_animated());

    // Only the newest 6 cards are visible; older conversations are counted in the hidden chip.
    hud.remove_card(1);
    hud.remove_card(2);
    for (int id = 10; id < 18; ++id)  // 8 cards
        hud.show_card(id, vc::core::CardKind::Info, "Note", "transcript", "detail");
    CHECK(hud.card_count() == 8);
    CHECK(hud.visible_count() == HudOverlay::kMaxVisibleCards);
    CHECK(hud.hidden_count() == 2);
    CHECK(hud.card_rect(10).isNull());
    CHECK(hud.card_rect(11).isNull());
    CHECK(!hud.card_rect(12).isNull());
    CHECK(!hud.card_rect(17).isNull());

    hud.remove_card(17);
    CHECK(hud.card_count() == 7);
    CHECK(!hud.has_card(17));
    for (int id = 12; id < 17; ++id) hud.remove_card(id);
    // Dismissing the newest cards brings the two previously hidden older conversations (10, 11) back into view.
    CHECK(hud.visible_count() == 2);
    CHECK(hud.hidden_count() == 0);
    CHECK(!hud.card_rect(10).isNull());
    CHECK(!hud.card_rect(11).isNull());
    hud.remove_card(10);
    hud.remove_card(11);
    CHECK(hud.visible_count() == 0);
    CHECK(hud.hidden_count() == 0);
}

TEST(hud_mouse_select_and_dismiss) {
    HudOverlay hud;
    hud.show_card(7, vc::core::CardKind::Done, "Done", "turn it down", "Volume set to 30 percent.");
    int dismissed = 0, selected = 0;
    hud.set_handlers([&](int id) { dismissed = id; }, [&](int id) { selected = id; });

    send_click(&hud, hud.card_rect(7).center());
    CHECK(selected == 7);
    CHECK(dismissed == 0);
    CHECK(hud.has_card(7));

    send_click(&hud, hud.close_rect(7).center());
    CHECK(dismissed == 7);
    CHECK(!hud.has_card(7));
    CHECK(hud.selected() == 0);
}

TEST(hud_toast_expiry_with_injected_clock) {
    HudOverlay hud;
    long long now = 1000;
    hud.set_clock_for_tests([&] { return now; });

    hud.show_notice(HudOverlay::kToastId, vc::core::CardKind::Info, "Settings saved", "", "All good", 5.0);
    CHECK(hud.has_card(HudOverlay::kToastId));
    now += 4000;
    hud.tick_now();
    CHECK(hud.has_card(HudOverlay::kToastId));
    now += 1500;
    hud.tick_now();
    CHECK(!hud.has_card(HudOverlay::kToastId));

    // Default toast duration is 5 s when 0 is passed (parity with the Windows overlay).
    hud.show_notice(HudOverlay::kToastId, vc::core::CardKind::Info, "Another", "", "", 0);
    now += 4999;
    hud.tick_now();
    CHECK(hud.has_card(HudOverlay::kToastId));
    now += 2;
    hud.tick_now();
    CHECK(!hud.has_card(HudOverlay::kToastId));

    // Conversation cards persist for 1 h of inactivity and call the dismiss handler when they expire.
    int dismissed = 0;
    hud.set_handlers([&](int id) { dismissed = id; }, nullptr);
    hud.show_card(3, vc::core::CardKind::Done, "Done", "hello", "world");
    now += HudOverlay::kHourMs - 1;
    hud.tick_now();
    CHECK(hud.has_card(3));
    CHECK(dismissed == 0);
    now += 2;
    hud.tick_now();
    CHECK(dismissed == 3);
    CHECK(!hud.has_card(3));
}

TEST(hud_listening_card_and_meter) {
    HudOverlay hud;
    float level = 0.8f;
    hud.set_level_source([&] { return level; });
    hud.show_notice(HudOverlay::kListenId, vc::core::CardKind::Listening, "Listening...", "", "Replying to hi", 0);
    CHECK(hud.has_card(HudOverlay::kListenId));
    CHECK(hud.close_rect(HudOverlay::kListenId).isNull());  // the live card has no dismiss button
    CHECK(hud.is_animated());
    CHECK(hud.card_rect(HudOverlay::kListenId).height() > 50);

    hud.tick_now();
    CHECK(std::fabs(hud.meter_bars().back() - level) < 1e-6f);

    // A transcribing/thinking card replaces the listening card.
    hud.show_notice(HudOverlay::kToastId, vc::core::CardKind::Thinking, "Thinking...", "", "", 5);
    CHECK(!hud.has_card(HudOverlay::kListenId));

    hud.hide_notice(HudOverlay::kListenId);
    CHECK(!hud.has_card(HudOverlay::kListenId));
}
