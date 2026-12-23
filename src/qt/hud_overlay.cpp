#include "qt/hud_overlay.h"
#include "posix/foreground.h"

#include <QCursor>
#include <QEvent>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QShowEvent>
#include <QTextLayout>
#include <QTextOption>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cmath>

#include "qt/theme.h"

#if defined(Q_OS_MACOS)
extern "C" void vc_mac_configure_hud_window(void* ns_view, bool on_all_spaces);
#endif
#if defined(VC_HAVE_LAYER_SHELL) && defined(Q_OS_LINUX)
#include <LayerShellQt/Window>
#endif

namespace vc::qt {
namespace {

constexpr unsigned kAccentListening = 0xEF4D54;
constexpr unsigned kAccentTranscribing = 0xF5B83F;
constexpr unsigned kAccentThinking = 0x739EFF;
constexpr unsigned kAccentRunning = 0x9F80FF;
constexpr unsigned kAccentDone = 0x4FD187;
constexpr unsigned kAccentError = 0xFF6161;
constexpr unsigned kAccentInfo = 0xB3BDCC;
constexpr int kMeterBars = 24;

long long steady_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

unsigned accent_rgb(core::CardKind k) {
    switch (k) {
        case core::CardKind::Listening: return kAccentListening;
        case core::CardKind::Dictating: return 0x22C7C7;
        case core::CardKind::Transcribing: return kAccentTranscribing;
        case core::CardKind::Thinking: return kAccentThinking;
        case core::CardKind::Running: return kAccentRunning;
        case core::CardKind::Done: return kAccentDone;
        case core::CardKind::Error: return kAccentError;
        default: return kAccentInfo;
    }
}

bool animated_kind(core::CardKind k) {
    return k == core::CardKind::Listening || k == core::CardKind::Dictating || k == core::CardKind::Transcribing || k == core::CardKind::Thinking ||
           k == core::CardKind::Running;
}

}  // namespace

HudOverlay::HudOverlay(QWidget* parent) : QWidget(parent) {
    setWindowFlags(Qt::WindowStaysOnTopHint | Qt::FramelessWindowHint | Qt::Tool | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_QuitOnClose, false);
    setFocusPolicy(Qt::NoFocus);
    setMouseTracking(true);
    setWindowTitle(QStringLiteral("VoiceController HUD"));
    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &HudOverlay::tick_now);
}

HudOverlay::~HudOverlay() = default;

void HudOverlay::configure(const std::string& corner, double opacity, const std::string& monitor) {
    corner_ = corner;
    monitor_ = monitor == "active" ? "active" : "primary";
    opacity_ = std::clamp(opacity, 0.3, 1.0);
    if (!cards_.empty()) relayout();
}

void HudOverlay::set_level_source(std::function<float()> f) { level_src_ = std::move(f); }

void HudOverlay::set_handlers(std::function<void(int)> on_dismiss, std::function<void(int)> on_select) {
    on_dismiss_ = std::move(on_dismiss);
    on_select_ = std::move(on_select);
}

HudOverlay::Card* HudOverlay::find(int id) {
    for (auto& c : cards_)
        if (c.id == id) return &c;
    return nullptr;
}

const HudOverlay::Card* HudOverlay::find(int id) const {
    for (const auto& c : cards_)
        if (c.id == id) return &c;
    return nullptr;
}

bool HudOverlay::has_card(int id) const { return find(id) != nullptr; }

long long HudOverlay::now_ms() const { return clock_ ? clock_() : steady_now_ms(); }

void HudOverlay::show_card(int id, core::CardKind kind, const std::string& status, const std::string& transcript,
                           const std::string& detail, long long ttl_ms, int message_count) {
    const long long now = now_ms();
    Card* existing = find(id);
    if (existing) {
        const long long shown = existing->shown_at;
        existing->kind = kind;
        existing->status = QString::fromStdString(status);
        existing->transcript = QString::fromStdString(transcript);
        existing->detail = QString::fromStdString(detail);
        existing->expires = ttl_ms > 0 ? now + ttl_ms : 0;
        existing->messages = message_count;
        existing->shown_at = shown;
    } else {
        Card c;
        c.id = id;
        c.kind = kind;
        c.status = QString::fromStdString(status);
        c.transcript = QString::fromStdString(transcript);
        c.detail = QString::fromStdString(detail);
        c.expires = ttl_ms > 0 ? now + ttl_ms : 0;
        c.shown_at = now;
        c.messages = message_count;
        cards_.push_back(std::move(c));
    }
    relayout();
    if (!isVisible()) {
        QWidget::show();
    } else {
        raise();
    }
}

void HudOverlay::remove_card(int id) {
    auto it = std::remove_if(cards_.begin(), cards_.end(), [&](const Card& c) { return c.id == id; });
    if (it == cards_.end()) return;
    cards_.erase(it, cards_.end());
    if (selected_ == id) selected_ = 0;
    if (hover_close_ == id) hover_close_ = 0;
    if (hover_card_ == id) hover_card_ = 0;
    relayout();
}

void HudOverlay::show_notice(int id, core::CardKind kind, const std::string& status, const std::string& transcript,
                             const std::string& detail, double autohide_seconds) {
    if (kind == core::CardKind::Listening || kind == core::CardKind::Dictating) {
        if (!has_card(kListenId)) {
            for (float& b : bars_) b = 0.f;
        }
        show_card(kListenId, kind, status, transcript, detail, 0);
        return;
    }
    // A finished/started recording replaces the listening card.
    if (kind == core::CardKind::Transcribing || kind == core::CardKind::Thinking) remove_card(kListenId);
    // Toasts always auto-hide (default 5 s); they are not conversations.
    show_card(id, kind, status, transcript, detail, static_cast<long long>((autohide_seconds > 0 ? autohide_seconds : 5.0) * 1000.0));
}

void HudOverlay::hide_notice(int id) { remove_card(id); }

void HudOverlay::set_selected(int id) {
    if (selected_ == id) return;
    selected_ = id;
    if (!cards_.empty()) relayout();
}

void HudOverlay::refresh_theme() {
    if (!cards_.empty()) relayout();
}

bool HudOverlay::is_animated() const {
    for (const auto& c : cards_)
        if (animated_kind(c.kind)) return true;
    return false;
}

QSize HudOverlay::sizeHint() const { return QSize(kWidth, static_cast<int>(std::ceil(total_h_))); }

void HudOverlay::relayout() {
    prep_.clear();
    hits_.clear();
    hidden_ = 0;
    total_h_ = 0;
    if (cards_.empty()) {
        timer_->stop();
        clearMask();
        if (isVisible()) QWidget::hide();
        update();
        return;
    }

    const Palette& pal = theme();
    const qreal W = kWidth, pad = kPad, gap = kGap, card_gap = kCardGap;
    const qreal textW = W - 2.0 * pad - 14.0 - 22.0;

    const QFont base = font();
    QFont status_font = base;
    status_font.setPixelSize(13);
    status_font.setWeight(QFont::DemiBold);
    QFont body_font = base;
    body_font.setPixelSize(15);
    body_font.setWeight(QFont::Normal);
    QFont detail_font = base;
    detail_font.setPixelSize(12);
    detail_font.setWeight(QFont::Normal);

    auto make_block = [&](const QString& text, const QFont& f, const QColor& c, int max_lines) {
        Block b;
        b.font = f;
        b.color = c;
        if (text.isEmpty() || max_lines <= 0) return b;
        const QFontMetricsF fm(f);
        b.line_h = std::max(1.0, fm.lineSpacing());
        QTextLayout layout(text, f);
        QTextOption opt;
        opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(opt);
        layout.beginLayout();
        std::vector<std::pair<int, int>> spans;
        while (true) {
            QTextLine line = layout.createLine();
            if (!line.isValid()) break;
            line.setLineWidth(textW);
            spans.emplace_back(line.textStart(), line.textLength());
            if (static_cast<int>(spans.size()) > max_lines) break;
        }
        layout.endLayout();
        const int count = std::min(static_cast<int>(spans.size()), max_lines);
        for (int i = 0; i < count; ++i) {
            const int start = spans[static_cast<size_t>(i)].first;
            const int len = spans[static_cast<size_t>(i)].second;
            QString s = text.mid(start, len);
            if (i == max_lines - 1 && static_cast<int>(spans.size()) > max_lines)
                s = fm.elidedText(text.mid(start), Qt::ElideRight, textW);
            b.lines << s;
        }
        return b;
    };

    // Draw order (top to bottom): conversations, toast, listening. Only the newest few are shown.
    std::vector<const Card*> order;
    for (const auto& c : cards_)
        if (c.id > 0) order.push_back(&c);
    if (const Card* t = find(kToastId)) order.push_back(t);
    if (const Card* l = find(kListenId)) order.push_back(l);
    while (static_cast<int>(order.size()) > kMaxVisibleCards) {
        order.erase(order.begin());
        ++hidden_;
    }

    qreal y = 0;
    if (hidden_ > 0) y += kHiddenChipHeight + card_gap;

    for (const Card* c : order) {
        Prepared p;
        p.id = c->id;
        p.kind = c->kind;
        p.shown_at = c->shown_at;
        p.selected = c->id > 0 && c->id == selected_;
        QString status = c->status;
        if (c->messages > 1 && c->id > 0) status += QStringLiteral("  -  %1 messages").arg(c->messages);
        p.status = make_block(status, status_font, color(pal.text), 1);
        p.transcript = make_block(c->transcript, body_font, color(pal.text, 0.96f), 2);
        p.detail = make_block(c->detail, detail_font, color(pal.sub), 5);
        if (p.selected)
            p.hint = make_block(QStringLiteral("Selected - hold the record button to reply"), detail_font,
                                color(pal.accent), 1);
        p.st_h = std::max(p.status.height(), 18.0);
        p.meter_h = c->kind == core::CardKind::Listening || c->kind == core::CardKind::Dictating ? 26.0 : 0.0;
        p.y = y;
        p.h = pad + p.st_h + (p.transcript.height() > 0 ? gap + p.transcript.height() : 0) +
              (p.detail.height() > 0 ? gap + p.detail.height() : 0) + (p.meter_h > 0 ? gap + p.meter_h : 0) +
              (p.hint.height() > 0 ? gap + p.hint.height() : 0) + pad;
        Hit hit;
        hit.id = c->id;
        hit.card = QRect(0, static_cast<int>(std::lround(p.y)), kWidth,
                         static_cast<int>(std::lround(p.y + p.h)) - static_cast<int>(std::lround(p.y)));
        if (c->kind != core::CardKind::Listening && c->kind != core::CardKind::Dictating) {
            const qreal cs = 24.0, cx = W - 10.0 - cs / 2.0, cy = p.y + 10.0 + cs / 2.0;
            hit.close = QRect(static_cast<int>(std::lround(cx - cs / 2.0)), static_cast<int>(std::lround(cy - cs / 2.0)),
                              static_cast<int>(cs), static_cast<int>(cs));
        }
        hits_.push_back(hit);
        prep_.push_back(std::move(p));
        y += prep_.back().h + card_gap;
    }

    total_h_ = y;
    if (!prep_.empty()) total_h_ -= card_gap;
    if (total_h_ < 1.0) total_h_ = 1.0;
    resize(kWidth, static_cast<int>(std::ceil(total_h_)));
    apply_input_mask();
    update_timer();
    position_on_screen();
    update();
}

void HudOverlay::apply_input_mask() {
    if (hits_.empty()) {
        clearMask();
        return;
    }
    QRegion region;
    for (const Hit& h : hits_) region += h.card;
    setMask(region);
}

void HudOverlay::position_on_screen() {
    QScreen* screen = nullptr;
    if (monitor_ == "active") {
        const auto front = platform::foreground_window();
        if (front.width > 0) {
            const QPoint centre(front.x + front.width / 2, front.y + front.height / 2);
            for (QScreen* s : QGuiApplication::screens()) {
#ifdef Q_OS_LINUX  // X11 reports device pixels; a screen's origin is in them too, its size is not
                const QRect area(s->geometry().topLeft(), s->geometry().size() * s->devicePixelRatio());
#else
                const QRect area = s->geometry();
#endif
                if (area.contains(centre)) screen = s;
            }
        }
        if (!screen) screen = QGuiApplication::screenAt(QCursor::pos());
    }
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    const QRect geo = screen->availableGeometry();
    const int w = width(), h = height();
    const int margin = 16;
    const int x = corner_ == "bottom_left" ? geo.left() + margin : geo.right() + 1 - w - margin;
    const int y = geo.bottom() + 1 - h - margin;
    move(x, y);
}

void HudOverlay::update_timer() {
    if (cards_.empty()) {
        timer_->stop();
        return;
    }
    const int want = is_animated() ? 33 : 500;
    if (timer_->isActive() && timer_->interval() == want) return;
    timer_->start(want);
}

void HudOverlay::tick_now() {
    const long long now = now_ms();
    // expire cards (copy ids first: handlers may modify the list)
    std::vector<int> expired;
    for (const auto& c : cards_)
        if (c.expires != 0 && now >= c.expires) expired.push_back(c.id);
    for (int id : expired) {
        if (id > 0 && on_dismiss_) on_dismiss_(id);  // the app tears the conversation down, which removes the card
        remove_card(id);
    }
    if (cards_.empty()) return;
    if (has_card(kListenId)) {
        const float lv = level_src_ ? level_src_() : 0.0f;
        for (int i = 0; i < kMeterBars - 1; ++i) bars_[i] = bars_[i + 1];
        bars_[kMeterBars - 1] = lv;
    }
    if (is_animated()) update();
}

void HudOverlay::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.fillRect(rect(), Qt::transparent);
    if (prep_.empty()) return;

    const Palette& pal = theme();
    const qreal W = kWidth, pad = kPad, gap = kGap, card_gap = kCardGap;
    qreal y = 0;

    if (hidden_ > 0) {
        const QString chip = hidden_ == 1
                                 ? QStringLiteral("1 older conversation hidden - dismiss some to see them")
                                 : QStringLiteral("%1 older conversations hidden - dismiss some to see them").arg(hidden_);
        QFont f = font();
        f.setPixelSize(12);
        p.setFont(f);
        p.setPen(color(pal.sub));
        const QFontMetricsF fm(f);
        p.drawText(QPointF(pad, y + 2.0 + fm.ascent()), chip);
        y += kHiddenChipHeight + card_gap;
    }

    const long long now = now_ms();
    auto draw_block = [&](const Block& b, qreal x, qreal& yy, bool advance) {
        if (b.lines.isEmpty()) return;
        p.setFont(b.font);
        p.setPen(b.color);
        const QFontMetricsF fm(b.font);
        for (int i = 0; i < b.lines.size(); ++i)
            p.drawText(QPointF(x, yy + i * b.line_h + fm.ascent()), b.lines[i]);
        if (advance) yy += b.height();
    };

    for (const Prepared& pr : prep_) {
        const bool hover = hover_card_ == pr.id && pr.id > 0;
        const QRectF card_rect_f(1.0, pr.y + 1.0, W - 2.0, pr.h - 2.0);
        QPainterPath card_path;
        card_path.addRoundedRect(card_rect_f, 14.0, 14.0);

        p.setPen(Qt::NoPen);
        p.setBrush(color(hover || pr.selected ? pal.hover_fill : pal.card, static_cast<float>(opacity_)));
        p.drawPath(card_path);
        if (pr.selected) {
            p.setPen(QPen(color(pal.accent), 1.8));
        } else {
            p.setPen(QPen(color(pal.border), 1.0));
        }
        p.setBrush(Qt::NoBrush);
        p.drawPath(card_path);

        // status dot (pulses while working)
        const long long t = now - pr.shown_at;
        const double pulse = animated_kind(pr.kind) ? 0.75 + 0.25 * std::sin(static_cast<double>(t) / 140.0) : 1.0;
        const QColor ac = color(accent_rgb(pr.kind));
        const qreal dot_y = pr.y + pad + pr.st_h / 2.0;
        QColor halo = ac;
        halo.setAlphaF(static_cast<float>(std::clamp(0.25 * pulse, 0.0, 1.0)));
        p.setPen(Qt::NoPen);
        p.setBrush(halo);
        p.drawEllipse(QPointF(pad + 5.0, dot_y), 9.0 * pulse, 9.0 * pulse);
        p.setBrush(ac);
        p.drawEllipse(QPointF(pad + 5.0, dot_y), 5.0, 5.0);

        const qreal x = pad + 14.0;
        qreal yy = pr.y + pad;
        if (!pr.status.lines.isEmpty()) {
            draw_block(pr.status, x, yy, false);
            yy += pr.st_h;
        }
        if (!pr.transcript.lines.isEmpty()) {
            yy += gap;
            draw_block(pr.transcript, x, yy, true);
        }
        if (!pr.detail.lines.isEmpty()) {
            yy += gap;
            draw_block(pr.detail, x, yy, true);
        }
        if (!pr.hint.lines.isEmpty()) {
            yy += gap;
            draw_block(pr.hint, x, yy, true);
        }
        if (pr.meter_h > 0) {
            yy += gap;
            const qreal bw = (W - 2.0 * pad) / kMeterBars;
            const qreal base = yy + pr.meter_h;
            p.setPen(Qt::NoPen);
            for (int i = 0; i < kMeterBars; ++i) {
                const qreal v = std::clamp(static_cast<double>(bars_[i]), 0.0, 1.0);
                const qreal bh = std::max(3.0, v * pr.meter_h);
                QColor bc = ac;
                bc.setAlphaF(static_cast<float>(0.35 + 0.65 * v));
                p.setBrush(bc);
                const qreal left = pad + i * bw + 1.5;
                const qreal right = pad + (i + 1) * bw - 1.5;
                p.drawRoundedRect(QRectF(left, base - bh, std::max(0.0, right - left), bh), 2.0, 2.0);
            }
        }

        // dismiss button (not on the live listening card)
        if (pr.kind != core::CardKind::Listening && pr.kind != core::CardKind::Dictating) {
            const qreal cs = 24.0, cx = W - 10.0 - cs / 2.0, cy = pr.y + 10.0 + cs / 2.0;
            const bool ch = hover_close_ == pr.id;
            if (ch) {
                p.setPen(Qt::NoPen);
                p.setBrush(color(pal.border));
                p.drawEllipse(QPointF(cx, cy), cs / 2.0, cs / 2.0);
            }
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(color(ch ? pal.text : pal.sub), 1.6));
            const qreal a = 4.2;
            p.drawLine(QPointF(cx - a, cy - a), QPointF(cx + a, cy + a));
            p.drawLine(QPointF(cx - a, cy + a), QPointF(cx + a, cy - a));
        }
    }
}

void HudOverlay::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    position_on_screen();
#if defined(Q_OS_MACOS)
    // winId() is an NSView* only on the Cocoa platform plugin; other plugins (offscreen in tests) return something
    // else, so never hand it to AppKit unless the app is actually running on Cocoa.
    if (QGuiApplication::platformName() == QStringLiteral("cocoa"))
        vc_mac_configure_hud_window(reinterpret_cast<void*>(winId()), true);
#endif
#if defined(VC_HAVE_LAYER_SHELL) && defined(Q_OS_LINUX)
    // Wayland: when layer-shell-qt is available, put the HUD on the overlay layer (keeps it above tiled windows and
    // out of the task switcher). Without layer-shell the HUD is a normal always-on-top window, which some Wayland
    // compositors ignore; X11/macOS use the native always-on-top flags set in the constructor.
    if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))) {
        if (LayerShellQt::Window* lw = LayerShellQt::Window::get(windowHandle())) {
            LayerShellQt::Window::Anchors anchors;
            anchors |= LayerShellQt::Window::AnchorBottom;
            anchors |= corner_ == "bottom_left" ? LayerShellQt::Window::AnchorLeft
                                                : LayerShellQt::Window::AnchorRight;
            lw->setAnchors(anchors);
            lw->setLayer(LayerShellQt::Window::LayerOverlay);
            lw->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
            lw->setScope(QStringLiteral("voicecontroller"));
        }
    }
#endif
}

void HudOverlay::mouseMoveEvent(QMouseEvent* event) {
    const QPoint pos = event->position().toPoint();
    int hc = 0, hk = 0;
    for (const Hit& h : hits_) {
        if (h.close.contains(pos)) hc = h.id;
        else if (h.card.contains(pos) && h.id > 0) hk = h.id;
        if (h.card.contains(pos) && !hc && !hk) hk = h.id;
    }
    if (hc != hover_close_ || hk != hover_card_) {
        hover_close_ = hc;
        hover_card_ = hk;
        const bool want_hand = hover_close_ != 0 || hover_card_ > 0;
        if (want_hand != hand_cursor_) {
            hand_cursor_ = want_hand;
            if (want_hand) setCursor(Qt::PointingHandCursor);
            else unsetCursor();
        }
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void HudOverlay::leaveEvent(QEvent* event) {
    if (hover_close_ != 0 || hover_card_ != 0) {
        hover_close_ = hover_card_ = 0;
        if (hand_cursor_) {
            hand_cursor_ = false;
            unsetCursor();
        }
        update();
    }
    QWidget::leaveEvent(event);
}

void HudOverlay::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    const QPoint pos = event->position().toPoint();
    for (const Hit& h : hits_) {
        if (!h.card.contains(pos)) continue;
        if (h.close.contains(pos)) {
            const int id = h.id;
            if (id > 0 && on_dismiss_) on_dismiss_(id);
            remove_card(id);
            event->accept();
            return;
        }
        if (h.id > 0 && on_select_) on_select_(h.id);  // the app decides (select / deselect)
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

QRect HudOverlay::card_rect(int id) const {
    for (const Hit& h : hits_)
        if (h.id == id) return h.card;
    return {};
}

QRect HudOverlay::close_rect(int id) const {
    for (const Hit& h : hits_)
        if (h.id == id) return h.close;
    return {};
}

QRegion HudOverlay::input_region() const {
    QRegion region;
    for (const Hit& h : hits_) region += h.card;
    return region;
}

bool HudOverlay::shows_selected_hint(int id) const {
    for (const Prepared& p : prep_)
        if (p.id == id) return !p.hint.lines.isEmpty();
    return false;
}

void HudOverlay::set_clock_for_tests(std::function<long long()> now_ms_fn) { clock_ = std::move(now_ms_fn); }

}  // namespace vc::qt
