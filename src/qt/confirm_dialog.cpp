#include "qt/confirm_dialog.h"

#include <QFont>
#include <QFrame>
#include <QGuiApplication>
#include <QScreen>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>

#include "qt/theme.h"

namespace vc::qt {

ConfirmDialog::ConfirmDialog(const std::string& description, int timeout_ms, QWidget* parent)
    : QDialog(parent), description_(QString::fromStdString(description)), timeout_ms_(timeout_ms) {
    setWindowTitle(QStringLiteral("VoiceController - confirm action"));
    setWindowFlags(Qt::Dialog | Qt::WindowStaysOnTopHint | Qt::Tool);
    setModal(true);
    setStyleSheet(style_sheet());
    setMinimumWidth(400);
    resize(440, 220);

    const Palette& pal = theme();
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(22, 16, 22, 16);
    root->setSpacing(12);

    auto* header = new QHBoxLayout();
    header->setSpacing(10);
    auto* dot = new QLabel(this);
    dot->setFixedSize(10, 10);
    dot->setStyleSheet(QStringLiteral("background-color: %1; border-radius: 5px;").arg(hex_color(pal.accent)));
    auto* title = new QLabel(QStringLiteral("VoiceController wants to:"), this);
    QFont tf = title->font();
    tf.setPixelSize(14);
    tf.setWeight(QFont::DemiBold);
    title->setFont(tf);
    header->addWidget(dot);
    header->addWidget(title, 1);
    root->addLayout(header);

    auto* card = new QFrame(this);
    card->setFrameShape(QFrame::NoFrame);
    card->setProperty("vcCard", true);
    card->setAttribute(Qt::WA_StyledBackground, true);
    auto* card_layout = new QVBoxLayout(card);
    card_layout->setContentsMargins(14, 12, 14, 12);
    text_ = new QLabel(description_, card);
    text_->setObjectName(QStringLiteral("confirmDescription"));
    text_->setWordWrap(true);
    text_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    text_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    card_layout->addWidget(text_, 1);
    root->addWidget(card, 1);

    auto* row = new QHBoxLayout();
    row->setSpacing(10);
    row->addStretch(1);
    allow_ = new QPushButton(QStringLiteral("Allow"), this);
    allow_->setObjectName(QStringLiteral("allowButton"));
    allow_->setAutoDefault(false);
    allow_->setDefault(false);
    allow_->setMinimumSize(110, 36);
    deny_ = new QPushButton(QStringLiteral("Deny"), this);
    deny_->setObjectName(QStringLiteral("denyButton"));
    deny_->setProperty("vcPrimary", true);
    deny_->setAutoDefault(true);
    deny_->setDefault(true);
    deny_->setMinimumSize(110, 36);
    row->addWidget(allow_);
    row->addWidget(deny_);
    root->addLayout(row);

    connect(allow_, &QPushButton::clicked, this, &QDialog::accept);
    connect(deny_, &QPushButton::clicked, this, &QDialog::reject);

    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, [this] {
        timed_out_ = true;
        reject();
    });
    deny_->setFocus(Qt::OtherFocusReason);
}

void ConfirmDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (!parentWidget()) {  // bottom right of the work area, like the Windows dialog (Wayland ignores positions)
        if (const QScreen* s = QGuiApplication::primaryScreen()) {
            const QRect area = s->availableGeometry();
            move(area.right() - frameGeometry().width() - 16, area.bottom() - frameGeometry().height() - 16);
        }
    }
    if (!timer_started_ && timeout_ms_ > 0) {
        timer_started_ = true;
        timer_->start(timeout_ms_);
    }
    raise();
    activateWindow();
    if (deny_) deny_->setFocus(Qt::OtherFocusReason);
}

bool show_confirm_dialog(const std::string& description, int timeout_ms, QWidget* parent) {
    ConfirmDialog dlg(description, timeout_ms, parent);
    dlg.exec();
    return dlg.result() == QDialog::Accepted;
}

}  // namespace vc::qt
