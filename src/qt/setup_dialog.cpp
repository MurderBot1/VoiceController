#include "qt/setup_dialog.h"

#include <QCoreApplication>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QMetaObject>
#include <QProgressBar>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

#include <chrono>
#include <string>
#include <utility>

#include "core/services.h"
#include "qt/theme.h"

namespace vc::qt {

SetupDialog::SetupDialog(std::vector<Backend> chain, QWidget* parent) : QDialog(parent), chain_(std::move(chain)) {
    for (Backend b : chain_)
        if (b != Backend::Cpu) has_gpu_ = true;

    setWindowTitle(QStringLiteral("VoiceController - first-time setup"));
    setStyleSheet(style_sheet());
    setMinimumSize(480, 240);
    resize(560, 270);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(28, 22, 28, 24);
    root->setSpacing(10);

    auto* title = new QLabel(QStringLiteral("Setting up VoiceController"), this);
    QFont tf = title->font();
    tf.setPixelSize(22);
    tf.setWeight(QFont::DemiBold);
    title->setFont(tf);
    root->addWidget(title);

    auto* desc = new QLabel(
        QStringLiteral("Downloading the local speech engine and voice models (about 1 GB, one time only). Everything runs "
                       "on your PC; nothing you say is uploaded."),
        this);
    desc->setProperty("vcRole", "sub");
    desc->setWordWrap(true);
    root->addWidget(desc);

    progress_ = new QProgressBar(this);
    progress_->setRange(0, 1000);
    progress_->setValue(0);
    progress_->setTextVisible(false);
    progress_->setFixedHeight(10);
    root->addWidget(progress_);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("setupStatus"));
    status_->setWordWrap(true);
    status_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    status_->setMinimumHeight(48);
    root->addWidget(status_, 1);

    auto* row = new QHBoxLayout();
    row->setSpacing(10);
    skip_ = new QPushButton(QStringLiteral("Skip GPU runtime"), this);
    skip_->setObjectName(QStringLiteral("skipGpuButton"));
    skip_->setMinimumSize(160, 36);
    skip_->setVisible(has_gpu_);
    quit_ = new QPushButton(QStringLiteral("Quit"), this);
    quit_->setObjectName(QStringLiteral("quitSetupButton"));
    quit_->setMinimumSize(100, 36);
    retry_ = new QPushButton(QStringLiteral("Retry"), this);
    retry_->setObjectName(QStringLiteral("retrySetupButton"));
    retry_->setProperty("vcPrimary", true);
    retry_->setMinimumSize(110, 36);
    retry_->setVisible(false);
    row->addWidget(skip_);
    row->addStretch(1);
    row->addWidget(retry_);
    row->addWidget(quit_);
    root->addLayout(row);

    connect(skip_, &QPushButton::clicked, this, [this] { skip_gpu(); });
    connect(retry_, &QPushButton::clicked, this, [this] { retry(); });
    connect(quit_, &QPushButton::clicked, this, [this] { reject(); });

    apply_status(QStringLiteral("Starting..."), false);
}

SetupDialog::~SetupDialog() {
    closing_ = true;
    cancel_.store(true);
    skip_flag_.store(true);
    if (worker_.joinable()) worker_.join();
}

void SetupDialog::repolish(QWidget* w) {
    if (!w) return;
    if (QStyle* s = w->style()) {
        s->unpolish(w);
        s->polish(w);
    }
    w->update();
}

void SetupDialog::apply_status(const QString& text, bool danger) {
    if (!status_) return;
    status_->setText(text);
    status_->setProperty("vcRole", danger ? QStringLiteral("danger") : QString());
    repolish(status_);
}

int SetupDialog::progress_permille() const { return progress_ ? progress_->value() : 0; }

QString SetupDialog::status_text() const { return status_ ? status_->text() : QString(); }

bool SetupDialog::skip_visible() const { return skip_ && !skip_->isHidden(); }

bool SetupDialog::retry_visible() const { return retry_ && !retry_->isHidden(); }

void SetupDialog::start() {
    if (worker_.joinable()) return;
    closing_ = false;
    start_worker();
}

void SetupDialog::start_worker() {
    if (worker_.joinable()) worker_.join();
    const std::uint64_t run_id = ++run_id_;
    failed_ = false;
    closing_ = false;
    completed_ok_ = false;
    unavailable_.clear();
    cancel_.store(false);
    progress_->setValue(0);
    progress_->setProperty("vcFailed", false);
    repolish(progress_);
    if (retry_) retry_->setVisible(false);
    apply_status(QStringLiteral("Starting..."), false);

    worker_ = std::thread([this, run_id] {
        core::init_worker_thread();
        auto last = std::chrono::steady_clock::now();
        provision::ProgressFn progress = [this, run_id, &last](const std::string& what, double fraction) {
            const auto now = std::chrono::steady_clock::now();
            if (fraction >= 0 && fraction < 1.0 &&
                std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count() < 100)
                return;
            last = now;
            const QString text = QString::fromStdString(what);
            const int permille = fraction >= 0 ? static_cast<int>(fraction * 1000.0) : -1;
            QMetaObject::invokeMethod(
                this,
                [this, run_id, text, permille] {
                    if (closing_ || failed_ || run_id != run_id_) return;
                    apply_status(text, false);
                    if (permille >= 0) progress_->setValue(permille > 1000 ? 1000 : permille);
                },
                Qt::QueuedConnection);
        };
        Runner runner = runner_;
        provision::EnsureResult r;
        if (runner) {
            r = runner(chain_, progress, &cancel_, &skip_flag_);
        } else {
            r = provision::ensure_all(chain_, progress, &cancel_, &skip_flag_);
        }
        QMetaObject::invokeMethod(this, [this, run_id, r] { on_result(run_id, r); }, Qt::QueuedConnection);
    });
}

void SetupDialog::on_result(std::uint64_t run_id, const provision::EnsureResult& r) {
    if (closing_ || run_id != run_id_) return;
    if (worker_.joinable()) worker_.join();

    if (r.ok) {
        completed_ok_ = true;
        unavailable_ = r.unavailable;
        failed_ = false;
        closing_ = true;
        ++run_id_;
        progress_->setValue(1000);
        progress_->setProperty("vcFailed", false);
        repolish(progress_);
        DoneFn done = done_;
        QMetaObject::invokeMethod(
            this, [this, done] { if (done) done(completed_ok_, unavailable_); }, Qt::QueuedConnection);
        QDialog::accept();
        return;
    }
    if (r.error == "cancelled") return;  // the quit path (reject/abort) reports cancellation itself

    failed_ = true;
    apply_status(QStringLiteral("Setup failed: %1\nCheck your internet connection and try again.")
                     .arg(QString::fromStdString(r.error)),
                 true);
    progress_->setProperty("vcFailed", true);
    repolish(progress_);
    if (retry_) retry_->setVisible(true);
}

void SetupDialog::skip_gpu() {
    if (!skip_ || !skip_->isEnabled()) return;
    skip_flag_.store(true);
    skip_->setEnabled(false);
}

void SetupDialog::retry() {
    if (!failed_) return;
    failed_ = false;
    if (worker_.joinable()) worker_.join();
    start_worker();
}

void SetupDialog::reject() {
    if (closing_) {
        QDialog::reject();
        return;
    }
    closing_ = true;
    cancel_.store(true);
    skip_flag_.store(true);
    ++run_id_;
    if (worker_.joinable()) worker_.join();
    QDialog::reject();
    DoneFn done = done_;
    QMetaObject::invokeMethod(this, [done] { if (done) done(false, {}); }, Qt::QueuedConnection);
}

void SetupDialog::abort() {
    closing_ = true;
    cancel_.store(true);
    skip_flag_.store(true);
    ++run_id_;
    if (worker_.joinable()) worker_.join();
    hide();
}

}  // namespace vc::qt
