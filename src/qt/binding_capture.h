#pragma once
// Push-to-talk binding editor (A10): chips for the current bindings, capture via HotkeyListener::capture(),
// risky-choice warnings and the OS permission banner. UI thread only; capture callbacks may arrive on any thread
// and are marshalled back to the UI thread.
#include <QWidget>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "platform/hotkey.h"

class QHBoxLayout;
class QKeyEvent;
class QLabel;
class QPushButton;

namespace vc::qt {

class BindingCapture : public QWidget {
    Q_OBJECT
public:
    static constexpr int kMaxBindings = 3;

    // optional: a single binding that may be left unset (dictation); no default, no permission banner.
    explicit BindingCapture(platform::HotkeyListener* listener, QWidget* parent = nullptr, bool optional = false);
    ~BindingCapture() override;

    void set_bindings(const std::vector<platform::Binding>& bindings);
    std::vector<platform::Binding> bindings() const { return bindings_; }
    std::string serialized() const;
    bool capturing() const { return capturing_; }
    std::string warning_text() const;

    bool add_binding(const platform::Binding& b);
    void remove_binding(int index);
    void reset_to_default();
    void start_capture();
    void cancel_capture();
    void refresh_permission();

    // Accessors for tests and for the settings window.
    std::string status_text() const;
    std::string permission_text() const;
    int chip_count() const;
    QPushButton* change_button() const { return change_btn_; }
    QPushButton* reset_button() const { return reset_btn_; }
    QLabel* warning_label() const { return warning_label_; }
    QLabel* permission_label() const { return permission_label_; }

signals:
    void bindingsChanged();
    void captureStateChanged(bool capturing);

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    struct Lifetime {
        std::atomic<bool> alive{true};
    };
    enum class AddResult { Ok, Invalid, Duplicate, Full };
    AddResult check_add(const platform::Binding& b) const;
    void handle_captured(const platform::Binding& b);
    void rebuild_chips();
    void update_ui();
    void set_status(const QString& s);

    platform::HotkeyListener* listener_ = nullptr;
    std::shared_ptr<Lifetime> life_;
    std::vector<platform::Binding> bindings_;
    bool capturing_ = false;
    bool optional_ = false;

    QWidget* chip_host_ = nullptr;
    QHBoxLayout* chip_layout_ = nullptr;
    QLabel* status_label_ = nullptr;
    QLabel* warning_label_ = nullptr;
    QLabel* permission_label_ = nullptr;
    QPushButton* permission_btn_ = nullptr;
    QPushButton* change_btn_ = nullptr;
    QPushButton* reset_btn_ = nullptr;
};

}  // namespace vc::qt
