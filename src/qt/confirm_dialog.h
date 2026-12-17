#pragma once
// Compact always-on-top Allow/Deny prompt for confirm-tier tool calls, matching src/ui/confirm.cpp (Windows).
// Deny is the default/focused button; Esc, closing the dialog or the 30 s timeout also deny. QtFrontend::confirm
// shows it on the UI thread.
#include <QDialog>
#include <QString>

#include <string>

class QLabel;
class QPushButton;
class QTimer;

namespace vc::qt {

class ConfirmDialog : public QDialog {
    Q_OBJECT
public:
    static constexpr int kDefaultTimeoutMs = 30000;

    explicit ConfirmDialog(const std::string& description, int timeout_ms = kDefaultTimeoutMs, QWidget* parent = nullptr);
    ~ConfirmDialog() override = default;

    QPushButton* allow_button() const { return allow_; }
    QPushButton* deny_button() const { return deny_; }
    QLabel* description_label() const { return text_; }
    QString description() const { return description_; }
    int timeout_ms() const { return timeout_ms_; }
    bool timed_out() const { return timed_out_; }

protected:
    void showEvent(QShowEvent* event) override;

private:
    QLabel* text_ = nullptr;
    QPushButton* allow_ = nullptr;
    QPushButton* deny_ = nullptr;
    QTimer* timer_ = nullptr;
    QString description_;
    int timeout_ms_ = kDefaultTimeoutMs;
    bool timed_out_ = false;
    bool timer_started_ = false;
};

// Runs the dialog modally on the current (UI) thread and returns true only when Allow was clicked.
bool show_confirm_dialog(const std::string& description, int timeout_ms = ConfirmDialog::kDefaultTimeoutMs,
                         QWidget* parent = nullptr);

}  // namespace vc::qt
