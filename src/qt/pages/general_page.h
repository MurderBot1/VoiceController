#pragma once
// General page of the Qt Settings window (A10): AI backend, local Ollama models, controls (including push-to-talk
// binding capture) and privacy notice. Mirrors the Windows Settings "General" page (src/ui/settings.cpp).
#include <QWidget>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "app/config.h"
#include "hw/gpu_detect.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QToolButton;

namespace vc::platform { class HotkeyListener; }

namespace vc::qt {

class BindingCapture;

class GeneralPage : public QWidget {
    Q_OBJECT
public:
    GeneralPage(const Config& cfg, const HardwareInfo& hw, platform::HotkeyListener* hotkeys,
                QWidget* parent = nullptr);
    ~GeneralPage() override;

    void load(const Config& cfg);
    // Copies the page's values into `cfg`. May write the API key to the OS secret store.
    void apply_to(Config& cfg);
    void apply_theme();

    BindingCapture* binding_capture() const { return binding_; }
    BindingCapture* dictation_capture() const { return dictation_; }
    QComboBox* provider_combo() const { return provider_; }
    QLineEdit* base_url_edit() const { return base_url_; }
    QLineEdit* api_key_edit() const { return api_key_; }
    QLineEdit* model_edit() const { return model_; }
    QComboBox* backend_combo() const { return backend_; }
    QComboBox* update_combo() const { return update_; }
    QComboBox* corner_combo() const { return corner_; }
    QComboBox* hud_monitor_combo() const { return hud_monitor_; }
    QCheckBox* speak_check() const { return speak_; }
    QCheckBox* suppress_check() const { return suppress_; }
    QCheckBox* autostart_check() const { return autostart_; }
    QCheckBox* screenshots_check() const { return screenshots_; }
    QLineEdit* github_token_edit() const { return github_token_; }
    QLabel* test_status_label() const { return test_status_; }
    QString status_text() const;
    bool download_active() const { return downloading_; }

    void refresh_local_models();
    void test_connection();
    void start_download(bool confirmed = false);

signals:
    void changed();

private:
    struct Lifetime {
        std::atomic<bool> alive{true};
    };
    void on_provider_changed(bool user);
    void on_test_result(bool ok, const std::string& message, const std::vector<std::string>& models);
    void on_local_models(bool ok, const std::vector<std::string>& names);
    void on_download_finished(bool ok, const std::string& err, const std::string& tag, bool cancelled);
    void set_dl_status(const QString& s);
    void set_dl_progress(const QString& s, int permille);
    void update_tier_items();
    void update_download_button();
    bool tier_installed(int idx) const;
    std::string provider_id() const;

    HardwareInfo hw_;
    platform::HotkeyListener* hotkeys_ = nullptr;
    std::shared_ptr<Lifetime> life_;
    std::string loaded_backend_ = "auto";
    bool loading_ = false;
    bool downloading_ = false;
    std::shared_ptr<std::atomic<bool>> dl_cancel_;

    std::vector<std::string> installed_;
    std::vector<std::string> models_;

    QComboBox* provider_ = nullptr;
    QLineEdit* base_url_ = nullptr;
    QLineEdit* api_key_ = nullptr;
    QLineEdit* model_ = nullptr;
    QToolButton* model_menu_ = nullptr;
    QPushButton* test_btn_ = nullptr;
    QLabel* test_status_ = nullptr;

    QComboBox* tier_ = nullptr;
    QPushButton* download_btn_ = nullptr;
    QPushButton* cancel_btn_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QLabel* dl_status_ = nullptr;

    BindingCapture* binding_ = nullptr;
    BindingCapture* dictation_ = nullptr;
    QLabel* dictation_clash_ = nullptr;
    void update_dictation_clash();
    QComboBox* corner_ = nullptr;
    QComboBox* hud_monitor_ = nullptr;
    QComboBox* backend_ = nullptr;
    QComboBox* update_ = nullptr;
    QCheckBox* speak_ = nullptr;
    QCheckBox* suppress_ = nullptr;
    QCheckBox* autostart_ = nullptr;
    QCheckBox* screenshots_ = nullptr;
    QLineEdit* github_token_ = nullptr;
    QLabel* detected_ = nullptr;
};

}  // namespace vc::qt
