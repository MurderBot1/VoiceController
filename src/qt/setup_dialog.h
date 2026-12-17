#pragma once
// First-run / repair progress window for macOS/Linux, with parity to src/ui/setup_progress.cpp (Windows):
// title + description, progress bar, status text (danger colour on failure), "Skip GPU runtime" (only when the
// backend chain contains a GPU backend), "Retry" (only after a failure) and "Quit". Runs provision::ensure_all on a
// worker thread and calls done(ok, unavailable) on the UI thread when finished; ok=false when the user quit.
#include <QDialog>
#include <QString>

#include <atomic>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

#include "hw/backend_select.h"
#include "install/provision.h"

class QLabel;
class QProgressBar;
class QPushButton;

namespace vc::qt {

class SetupDialog : public QDialog {
    Q_OBJECT
public:
    using DoneFn = std::function<void(bool ok, std::vector<Backend> unavailable)>;
    // Same contract as provision::ensure_all; injectable so tests never touch the network.
    using Runner = std::function<provision::EnsureResult(const std::vector<Backend>& chain, const provision::ProgressFn& progress,
                                                         const std::atomic<bool>* cancel, const std::atomic<bool>* skip_gpu)>;

    explicit SetupDialog(std::vector<Backend> chain, QWidget* parent = nullptr);
    ~SetupDialog() override;

    void set_done_callback(DoneFn fn) { done_ = std::move(fn); }
    void set_runner(Runner r) { runner_ = std::move(r); }

    void start();   // starts provisioning on a worker thread (no-op while already running)
    void abort();   // cancel, join the worker and hide without invoking the done callback (app shutdown)
    void skip_gpu();
    void retry();

    bool failed() const { return failed_; }
    bool is_working() const { return worker_.joinable() && !failed_ && !closing_; }
    int progress_permille() const;
    QString status_text() const;
    bool skip_visible() const;
    bool retry_visible() const;
    const std::vector<Backend>& chain() const { return chain_; }
    bool has_gpu_backend() const { return has_gpu_; }

    QProgressBar* progress_bar() const { return progress_; }
    QLabel* status_label() const { return status_; }
    QPushButton* skip_button() const { return skip_; }
    QPushButton* retry_button() const { return retry_; }
    QPushButton* quit_button() const { return quit_; }

    void reject() override;  // Quit / Esc / window close: cancel, join worker, then done(false, {})

private:
    void start_worker();
    void on_result(std::uint64_t run_id, const provision::EnsureResult& r);
    void apply_status(const QString& text, bool danger);
    static void repolish(QWidget* w);

    std::vector<Backend> chain_;
    DoneFn done_;
    Runner runner_;
    bool has_gpu_ = false;

    QLabel* status_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QPushButton* skip_ = nullptr;
    QPushButton* retry_ = nullptr;
    QPushButton* quit_ = nullptr;

    std::atomic<bool> cancel_{false};
    std::atomic<bool> skip_flag_{false};
    std::thread worker_;
    std::uint64_t run_id_ = 0;
    bool failed_ = false;
    bool closing_ = false;
    bool completed_ok_ = false;
    std::vector<Backend> unavailable_;
};

}  // namespace vc::qt
