#include "qt/binding_capture.h"

#include <QCoreApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>

#include "platform/binding_util.h"

#ifdef __APPLE__
#include "mac/permissions_mac.h"
#endif

namespace vc::qt {
namespace {

constexpr const char* kDefaultBinding = "mouse:x1";

std::string risky_warning(const platform::Binding& b) {
    std::string w = platform::binding_warning(b);
    if (w.empty() && b.kind == platform::Binding::Kind::Key && b.modifiers == 0 && b.key.size() == 1) {
        const char c = b.key[0];
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            w = "Typing this key will trigger push-to-talk (and be blocked) while suppression is on.";
    }
    return w;
}

}  // namespace

BindingCapture::BindingCapture(platform::HotkeyListener* listener, QWidget* parent, bool optional)
    : QWidget(parent), listener_(listener), life_(std::make_shared<Lifetime>()), optional_(optional) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(8);

    auto* row = new QHBoxLayout();
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    chip_host_ = new QWidget(this);
    chip_layout_ = new QHBoxLayout(chip_host_);
    chip_layout_->setContentsMargins(0, 0, 0, 0);
    chip_layout_->setSpacing(8);
    row->addWidget(chip_host_, 1);
    change_btn_ = new QPushButton(QStringLiteral("Change"), this);
    change_btn_->setObjectName(QStringLiteral("secondary"));
    change_btn_->setToolTip(QStringLiteral("Click, then press the key or mouse button you want to hold"));
    reset_btn_ = new QPushButton(optional_ ? QStringLiteral("Clear") : QStringLiteral("Reset to default"), this);
    reset_btn_->setObjectName(QStringLiteral("secondary"));
    row->addWidget(change_btn_);
    row->addWidget(reset_btn_);
    root->addLayout(row);

    status_label_ = new QLabel(this);
    status_label_->setObjectName(QStringLiteral("hint"));
    status_label_->setWordWrap(true);
    root->addWidget(status_label_);

    warning_label_ = new QLabel(this);
    warning_label_->setObjectName(QStringLiteral("warn"));
    warning_label_->setWordWrap(true);
    root->addWidget(warning_label_);

    auto* perm_row = new QHBoxLayout();
    perm_row->setContentsMargins(0, 0, 0, 0);
    perm_row->setSpacing(8);
    permission_label_ = new QLabel(this);
    permission_label_->setObjectName(QStringLiteral("permission"));
    permission_label_->setWordWrap(true);
    perm_row->addWidget(permission_label_, 1);
    permission_btn_ = new QPushButton(QStringLiteral("Open permission settings"), this);
    permission_btn_->setObjectName(QStringLiteral("secondary"));
    perm_row->addWidget(permission_btn_);
    root->addLayout(perm_row);

    connect(change_btn_, &QPushButton::clicked, this, [this] {
        if (capturing_)
            cancel_capture();
        else
            start_capture();
    });
    connect(reset_btn_, &QPushButton::clicked, this, &BindingCapture::reset_to_default);
    connect(permission_btn_, &QPushButton::clicked, this, [this] {
#ifdef __APPLE__
        platform::mac::request_permissions();
#endif
        refresh_permission();
    });

    if (!optional_) bindings_ = platform::Binding::parse_list(kDefaultBinding);
    refresh_permission();
    rebuild_chips();
    update_ui();
}

BindingCapture::~BindingCapture() {
    life_->alive.store(false);
    if (capturing_) {
        capturing_ = false;
        if (listener_) listener_->cancel_capture();
    }
}

void BindingCapture::set_bindings(const std::vector<platform::Binding>& bindings) {
    bindings_.clear();
    for (const auto& b : bindings) {
        if (!b.valid() || static_cast<int>(bindings_.size()) >= kMaxBindings) continue;
        if (std::find(bindings_.begin(), bindings_.end(), b) != bindings_.end()) continue;
        bindings_.push_back(b);
        if (optional_) break;
    }
    if (bindings_.empty() && !optional_) bindings_ = platform::Binding::parse_list(kDefaultBinding);
    rebuild_chips();
    update_ui();
}

std::string BindingCapture::serialized() const { return platform::Binding::list_to_string(bindings_); }

std::string BindingCapture::warning_text() const {
    std::string out;
    for (const auto& b : bindings_) {
        std::string w = risky_warning(b);
        if (w.empty()) continue;
        if (!out.empty()) out += "\n";
        out += b.describe() + ": " + w;
    }
    return out;
}

BindingCapture::AddResult BindingCapture::check_add(const platform::Binding& b) const {
    if (!b.valid() || b.to_string().empty() || b.describe().empty()) return AddResult::Invalid;
    if (std::find(bindings_.begin(), bindings_.end(), b) != bindings_.end()) return AddResult::Duplicate;
    if (static_cast<int>(bindings_.size()) >= kMaxBindings) return AddResult::Full;
    return AddResult::Ok;
}

bool BindingCapture::add_binding(const platform::Binding& b) {
    switch (check_add(b)) {
    case AddResult::Ok: break;
    case AddResult::Invalid: set_status(QStringLiteral("That key or button cannot be used.")); return false;
    case AddResult::Duplicate: set_status(QStringLiteral("That binding is already in the list.")); return false;
    case AddResult::Full: set_status(QStringLiteral("You can set up to 3 bindings.")); return false;
    }
    bindings_.push_back(b);
    set_status(QStringLiteral("Added ") + QString::fromStdString(b.describe()) + QStringLiteral("."));
    rebuild_chips();
    update_ui();
    emit bindingsChanged();
    return true;
}

void BindingCapture::remove_binding(int index) {
    if (index < 0 || index >= static_cast<int>(bindings_.size())) return;
    bindings_.erase(bindings_.begin() + index);
    if (bindings_.empty() && !optional_) bindings_ = platform::Binding::parse_list(kDefaultBinding);
    set_status(QString());
    rebuild_chips();
    update_ui();
    emit bindingsChanged();
}

void BindingCapture::reset_to_default() {
    if (capturing_) cancel_capture();
    bindings_ = platform::Binding::parse_list(optional_ ? "" : kDefaultBinding);
    set_status(optional_ ? QString() : QStringLiteral("Reset to the default (Mouse 4 - Back)."));
    rebuild_chips();
    update_ui();
    emit bindingsChanged();
}

void BindingCapture::start_capture() {
    if (capturing_) return;
    if (!listener_) {
        set_status(QStringLiteral("Global push-to-talk input is unavailable."));
        return;
    }
    capturing_ = true;
    auto life = life_;
    QPointer<BindingCapture> self(this);
    listener_->capture([life, self](const platform::Binding& b) {
        if (!life->alive.load()) return;
        QCoreApplication* app = QCoreApplication::instance();
        if (!app) return;
        QMetaObject::invokeMethod(
            app,
            [life, self, b] {
                if (!life->alive.load() || !self) return;
                self->handle_captured(b);
            },
            Qt::QueuedConnection);
    });
    set_status(QStringLiteral("Press the key or mouse button... (Esc to cancel)"));
    update_ui();
    emit captureStateChanged(true);
}

void BindingCapture::cancel_capture() {
    if (!capturing_) return;
    capturing_ = false;
    if (listener_) listener_->cancel_capture();
    set_status(QStringLiteral("Capture cancelled."));
    update_ui();
    emit captureStateChanged(false);
}

void BindingCapture::refresh_permission() {
    permission_label_->setText(listener_ ? QString::fromStdString(listener_->permission_problem()) : QString());
    update_ui();
}

void BindingCapture::handle_captured(const platform::Binding& b) {
    if (!capturing_) return;  // cancelled while the callback was in flight
    capturing_ = false;
    emit captureStateChanged(false);
    if (!b.valid()) {
        set_status(QStringLiteral("Capture cancelled."));
        update_ui();
        return;
    }
    if (optional_) bindings_.clear();  // a new choice replaces the old one
    switch (check_add(b)) {
    case AddResult::Ok: break;
    case AddResult::Invalid: set_status(QStringLiteral("That key or button cannot be used.")); update_ui(); return;
    case AddResult::Duplicate: set_status(QStringLiteral("That binding is already in the list.")); update_ui(); return;
    case AddResult::Full: set_status(QStringLiteral("You can set up to 3 bindings.")); update_ui(); return;
    }
    bindings_.push_back(b);
    set_status(QStringLiteral("Added ") + QString::fromStdString(b.describe()) + QStringLiteral("."));
    rebuild_chips();
    update_ui();
    emit bindingsChanged();
}

void BindingCapture::rebuild_chips() {
    while (QLayoutItem* item = chip_layout_->takeAt(0)) {
        if (QWidget* w = item->widget()) w->deleteLater();
        delete item;
    }
    if (bindings_.empty()) {
        auto* none = new QLabel(optional_ ? QStringLiteral("Not set") : QStringLiteral("No push-to-talk binding set."), chip_host_);
        none->setObjectName(QStringLiteral("hint"));
        chip_layout_->addWidget(none);
    }
    for (int i = 0; i < static_cast<int>(bindings_.size()); ++i) {
        auto* chip = new QFrame(chip_host_);
        chip->setObjectName(QStringLiteral("bindingChip"));
        auto* lay = new QHBoxLayout(chip);
        lay->setContentsMargins(10, 4, 4, 4);
        lay->setSpacing(4);
        auto* text = new QLabel(QString::fromStdString(bindings_[i].describe()), chip);
        text->setObjectName(QStringLiteral("chipLabel"));
        lay->addWidget(text);
        auto* rm = new QToolButton(chip);
        rm->setObjectName(QStringLiteral("chipRemove"));
        rm->setText(QStringLiteral("\u00d7"));
        rm->setToolTip(QStringLiteral("Remove this binding"));
        rm->setCursor(Qt::PointingHandCursor);
        connect(rm, &QToolButton::clicked, this, [this, i] { remove_binding(i); });
        lay->addWidget(rm);
        chip_layout_->addWidget(chip);
    }
    chip_layout_->addStretch(1);
    update_ui();
}

void BindingCapture::update_ui() {
    change_btn_->setEnabled(!capturing_ && (optional_ || static_cast<int>(bindings_.size()) < kMaxBindings));
    change_btn_->setText(capturing_ ? QStringLiteral("Listening...") : QStringLiteral("Change"));
    reset_btn_->setEnabled(!capturing_ && serialized() != (optional_ ? "" : kDefaultBinding));

    status_label_->setVisible(!status_label_->text().isEmpty());

    const std::string warn = warning_text();
    warning_label_->setText(QString::fromStdString(warn));
    warning_label_->setVisible(!warn.empty());

    const QString perm = listener_ && !optional_ ? QString::fromStdString(listener_->permission_problem()) : QString();
    permission_label_->setText(perm);
    permission_label_->setVisible(!perm.isEmpty());
    permission_btn_->setVisible(!perm.isEmpty());
}

void BindingCapture::set_status(const QString& s) {
    status_label_->setText(s);
    status_label_->setVisible(!s.isEmpty());
}

std::string BindingCapture::status_text() const { return status_label_->text().toStdString(); }

std::string BindingCapture::permission_text() const { return permission_label_->text().toStdString(); }

int BindingCapture::chip_count() const { return chip_layout_->count() - 1; }  // minus the trailing stretch

void BindingCapture::keyPressEvent(QKeyEvent* e) {
    if (capturing_ && e->key() == Qt::Key_Escape) {
        cancel_capture();
        e->accept();
        return;
    }
    QWidget::keyPressEvent(e);
}

}  // namespace vc::qt
