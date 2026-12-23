#include "qt/capture_ui.h"

#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QThread>
#include <QTimer>
#include <QWidget>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

#include "posix/capture_unix.h"

namespace vc::qt {
namespace {
namespace cap = vc::capture::posix;

// Desktop coordinates are points on macOS (as in Qt) and pixels on X11 (Qt divides sizes by the scale there).
double native_scale(const QScreen* s) {
#ifdef Q_OS_MACOS
    (void)s;
    return 1.0;
#else
    return s->devicePixelRatio();
#endif
}

QScreen* screen_of(const cap::Rect& monitor) {
    for (QScreen* s : QGuiApplication::screens())
        if (s->geometry().topLeft() == QPoint(monitor.x, monitor.y)) return s;
    return QGuiApplication::primaryScreen();
}

class Indicator : public QWidget {
public:
    Indicator(const cap::Rect& monitor, const cap::Rect& captured, std::function<void()> on_stop)
        : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool | Qt::WindowDoesNotAcceptFocus) {
        setAttribute(Qt::WA_ShowWithoutActivating);
#ifdef Q_OS_MACOS
        setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
        setWindowTitle(QStringLiteral("VoiceController recording"));
        setFixedSize(220, 44);
        stop_ = new QPushButton(QStringLiteral("Stop"), this);
        stop_->setGeometry(136, 8, 76, 28);
        stop_->setFocusPolicy(Qt::NoFocus);
        stop_->setStyleSheet(QStringLiteral("QPushButton { background: #ef4d54; color: #f0f2f8; border: none; font-weight: 600; }"
                                            "QPushButton:disabled { background: #464a56; }"));
        connect(stop_, &QPushButton::clicked, this, [this, on_stop] {
            stop_->setEnabled(false);
            stop_->setText(QStringLiteral("Saving"));
            on_stop();
        });
        since_.start();
        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this] { update(); });
        timer->start(250);

        const QScreen* screen = screen_of(monitor);
        const QRect area = screen->availableGeometry();
        QPoint at(area.center().x() - width() / 2, area.top() + 8);
        // Out of the recorded part where possible (X11 cannot keep a window out of a capture).
        const double scale = native_scale(screen);
        const QPoint origin = screen->geometry().topLeft();
        const QRect recorded(origin.x() + int((captured.x - origin.x()) / scale), origin.y() + int((captured.y - origin.y()) / scale),
                             int(captured.w / scale), int(captured.h / scale));
        if (recorded.intersects(QRect(at, size())) && recorded.bottom() + 8 + height() < area.bottom())
            at.setY(recorded.bottom() + 8);
        move(at);
        show();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(28, 30, 36));
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(239, 77, 84));
        p.drawEllipse(QRectF(14, 16, 12, 12));
        QFont f = font();
        f.setWeight(QFont::DemiBold);
        f.setPixelSize(15);
        p.setFont(f);
        p.setPen(QColor(240, 242, 248));
        const qint64 s = since_.elapsed() / 1000;
        p.drawText(QRect(40, 0, 96, height()), Qt::AlignVCenter | Qt::AlignLeft,
                   QStringLiteral("REC  %1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0')));
    }
    void mousePressEvent(QMouseEvent* e) override { drag_ = e->globalPosition().toPoint() - pos(); }
    void mouseMoveEvent(QMouseEvent* e) override {  // drag it out of the way
        if (e->buttons() & Qt::LeftButton) move(e->globalPosition().toPoint() - drag_);
    }

private:
    QPushButton* stop_;
    QElapsedTimer since_;
    QPoint drag_;
};

struct Selection {
    std::mutex mu;
    std::condition_variable cv;
    bool done = false, ok = false;
    cap::Rect rect;
    void finish(bool good, const cap::Rect& r = {}) {
        std::lock_guard<std::mutex> lk(mu);
        if (done) return;
        done = true;
        ok = good;
        rect = r;
        cv.notify_all();
    }
};

class RegionOverlay : public QWidget {
public:
    RegionOverlay(QScreen* screen, std::shared_ptr<Selection> result)
        : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool), screen_(screen), result_(std::move(result)) {
        setAttribute(Qt::WA_DeleteOnClose);
#ifdef Q_OS_MACOS
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#else
        desktop_ = screen->grabWindow(0);  // translucent windows need a compositor, which not every desktop has
#endif
        setCursor(Qt::CrossCursor);
        setGeometry(screen->geometry());
        show();
        raise();
        activateWindow();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        if (!desktop_.isNull()) p.drawPixmap(rect(), desktop_);
        const QRect chosen = QRect(a_, b_).normalized();
        QRegion shade(rect());
        if (dragging_) shade -= QRegion(chosen);
        p.save();
        p.setClipRegion(shade);
        p.fillRect(rect(), QColor(0, 0, 0, 110));
        p.restore();
        if (dragging_) {
            p.setPen(QPen(Qt::white, 2));
            p.drawRect(chosen.adjusted(-1, -1, 1, 1));
        }
        p.setPen(Qt::white);
        QFont f = font();
        f.setPixelSize(22);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.drawText(rect().adjusted(0, 32, 0, 0), Qt::AlignHCenter | Qt::AlignTop,
                   QStringLiteral("Drag to select a region  -  Esc to cancel"));
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::RightButton) {
            result_->finish(false);
            return;
        }
        a_ = b_ = e->position().toPoint();
        dragging_ = true;
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (!dragging_) return;
        b_ = e->position().toPoint();
        update();
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (!dragging_) return;
        dragging_ = false;
        b_ = e->position().toPoint();
        const QRect r = QRect(a_, b_).normalized();
        if (r.width() < 8 || r.height() < 8) {  // a mere click: keep waiting for a drag
            update();
            return;
        }
        const double scale = native_scale(screen_);
        const QPoint origin = screen_->geometry().topLeft();
        result_->finish(true, {origin.x() + int(r.x() * scale), origin.y() + int(r.y() * scale), int(r.width() * scale),
                               int(r.height() * scale)});
    }
    void keyPressEvent(QKeyEvent* e) override {
        if (e->key() == Qt::Key_Escape) result_->finish(false);
    }

private:
    QScreen* screen_;
    std::shared_ptr<Selection> result_;
    QPixmap desktop_;
    QPoint a_, b_;
    bool dragging_ = false;
};

template <class F>
void on_ui(F f) {
    if (qApp) QMetaObject::invokeMethod(qApp, std::move(f), Qt::QueuedConnection);
}

}  // namespace

void install_capture_ui() {
    cap::UiHooks hooks;
    hooks.indicator = [](const cap::Rect& monitor, const cap::Rect& captured, std::function<void()> on_stop) {
        auto widget = std::make_shared<QPointer<QWidget>>();
        on_ui([widget, monitor, captured, on_stop] { *widget = new Indicator(monitor, captured, on_stop); });
        // Queued, never waited for: the UI thread may itself be waiting for the recording to stop (quit).
        return std::function<void()>([widget] { on_ui([widget] { delete widget->data(); }); });
    };
    hooks.select_region = [](const std::atomic<bool>* cancel, cap::Rect& out) {
        if (!qApp || QThread::currentThread() == qApp->thread()) return false;
        auto result = std::make_shared<Selection>();
        auto overlays = std::make_shared<std::vector<QPointer<QWidget>>>();
        on_ui([result, overlays] {
            for (QScreen* s : QGuiApplication::screens()) overlays->push_back(new RegionOverlay(s, result));
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        bool ok = false;
        {
            std::unique_lock<std::mutex> lk(result->mu);
            while (!result->done && std::chrono::steady_clock::now() < deadline && !(cancel && cancel->load()))
                result->cv.wait_for(lk, std::chrono::milliseconds(50));
            ok = result->done && result->ok;
            if (ok) out = result->rect;
        }
        on_ui([overlays] {
            for (auto& w : *overlays)
                if (w) w->close();
        });
        return ok;
    };
    hooks.copy_png = [](const std::vector<unsigned char>& png) {
        QImage image = QImage::fromData(png.data(), int(png.size()), "PNG");
        if (image.isNull() || !qApp) return false;
        on_ui([image] { QGuiApplication::clipboard()->setImage(image); });
        return true;
    };
    cap::set_ui_hooks(std::move(hooks));
}

}  // namespace vc::qt
