#include "qt/teach_window.h"

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <memory>

#include "posix/teach_unix.h"

namespace vc::qt {
namespace {
using teach::unix_rec::SaveResult;

// Only touched on the UI thread.
QPointer<QWidget> g_indicator;
QPointer<QDialog> g_review;

template <class F>
void on_ui(F f) {
    if (qApp) QMetaObject::invokeMethod(qApp, std::move(f), Qt::QueuedConnection);
}

void drop(QWidget* w) {
    if (!w) return;
    w->hide();
    w->deleteLater();
}

// A small always-on-top bar that never takes the focus: clicking it must not disturb what is being shown.
void show_indicator(int seconds, std::function<void(bool discard)> finish) {
    drop(g_indicator);
    auto* bar = new QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
    bar->setAttribute(Qt::WA_ShowWithoutActivating);
    bar->setAttribute(Qt::WA_MacAlwaysShowToolWindow);
    bar->setWindowTitle(QStringLiteral("VoiceController is watching"));
    auto* row = new QHBoxLayout(bar);
    auto* label = new QLabel(bar);
    auto* done = new QPushButton(QStringLiteral("Done"), bar);
    auto* discard = new QPushButton(QStringLiteral("Discard"), bar);
    for (auto* b : {done, discard}) b->setFocusPolicy(Qt::NoFocus);
    row->addWidget(label);
    row->addWidget(done);
    row->addWidget(discard);

    auto left = std::make_shared<int>(seconds);
    auto text = [label, left] {
        label->setText(QStringLiteral("● Watching  %1:%2").arg(*left / 60).arg(*left % 60, 2, 10, QLatin1Char('0')));
    };
    text();
    auto* timer = new QTimer(bar);
    QObject::connect(timer, &QTimer::timeout, bar, [left, text] {
        if (*left > 0) --*left;
        text();
    });
    timer->start(1000);
    QObject::connect(done, &QPushButton::clicked, bar, [finish] { finish(false); });
    QObject::connect(discard, &QPushButton::clicked, bar, [finish] { finish(true); });

    bar->adjustSize();
    if (QScreen* screen = QGuiApplication::primaryScreen()) {
        const QRect area = screen->availableGeometry();
        bar->move(area.center().x() - bar->width() / 2, area.top() + 12);
    }
    g_indicator = bar;
    bar->show();
}

void show_review(const std::string& text, const std::string& suggested, bool can_save,
                 std::function<SaveResult(const std::string&, bool)> save, std::function<void()> closed) {
    drop(g_review);
    auto* dialog = new QDialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("Review what I learned"));
    dialog->resize(560, 440);
    auto* column = new QVBoxLayout(dialog);
    auto* body = new QPlainTextEdit(QString::fromStdString(text), dialog);
    body->setReadOnly(true);
    auto* name = new QLineEdit(QString::fromStdString(suggested), dialog);
    name->setMaxLength(60);
    name->setPlaceholderText(QStringLiteral("Name for this routine"));
    auto* status = new QLabel(dialog);
    status->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(dialog);
    auto* save_button = buttons->addButton(QStringLiteral("Save"), QDialogButtonBox::ActionRole);
    auto* discard = buttons->addButton(QStringLiteral("Discard"), QDialogButtonBox::RejectRole);
    save_button->setAutoDefault(false);  // a stray Enter must never save
    save_button->setEnabled(can_save);
    discard->setDefault(true);
    column->addWidget(body);
    column->addWidget(name);
    column->addWidget(status);
    column->addWidget(buttons);

    QObject::connect(discard, &QPushButton::clicked, dialog, &QDialog::reject);
    QObject::connect(save_button, &QPushButton::clicked, dialog, [dialog, name, status, save] {
        const std::string wanted = name->text().trimmed().toStdString();
        SaveResult r = save(wanted, false);
        if (!r.saved && r.exists) {
            if (QMessageBox::question(dialog, QStringLiteral("Replace routine?"),
                                      QStringLiteral("A routine with that name already exists. Replace it?"),
                                      QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
                return;
            r = save(wanted, true);
        }
        if (r.saved) dialog->accept();
        else status->setText(QString::fromStdString(r.error));
    });
    auto told = std::make_shared<bool>(false);
    QObject::connect(dialog, &QObject::destroyed, qApp, [closed, told] {
        if (!*told) closed();
        *told = true;
    });
    QTimer::singleShot(10 * 60 * 1000, dialog, &QDialog::reject);  // unattended recordings are thrown away
    g_review = dialog;
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

}  // namespace

void install_teach_ui() {
    teach::unix_rec::Ui ui;
    ui.show_indicator = [](int seconds, std::function<void(bool)> finish) {
        on_ui([seconds, finish = std::move(finish)] { show_indicator(seconds, finish); });
    };
    ui.hide_indicator = [] { on_ui([] { drop(g_indicator); }); };
    ui.review = [](std::string text, std::string name, bool can_save,
                   std::function<SaveResult(const std::string&, bool)> save, std::function<void()> closed) {
        on_ui([text = std::move(text), name = std::move(name), can_save, save = std::move(save), closed = std::move(closed)] {
            show_review(text, name, can_save, save, closed);
        });
    };
    ui.close_review = [] { on_ui([] { drop(g_review); }); };
    teach::unix_rec::set_ui(std::move(ui));
}

}  // namespace vc::qt
