// Offscreen tests for the confirmation dialog (Allow/Deny/timeout) and the first-run setup progress dialog.
#include <QAction>
#include <QApplication>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVariant>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include "install/provision.h"
#include "qt/confirm_dialog.h"
#include "qt/setup_dialog.h"
#include "test.h"
#include "unix/test_qt_util.h"

using namespace vc::qt;

// ---------------------------------------------------------------------------------------------------- confirm dialog

TEST(confirm_dialog_defaults_allow_and_deny) {
    ConfirmDialog allow_dlg("Run rm -rf /tmp/old-logs");
    CHECK(allow_dlg.description() == QStringLiteral("Run rm -rf /tmp/old-logs"));
    CHECK(allow_dlg.allow_button()->objectName() == QStringLiteral("allowButton"));
    CHECK(allow_dlg.deny_button()->objectName() == QStringLiteral("denyButton"));
    CHECK(allow_dlg.deny_button()->isDefault());  // Deny is the safe default
    CHECK(!allow_dlg.allow_button()->isDefault());
    CHECK(allow_dlg.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    CHECK(allow_dlg.description_label()->objectName() == QStringLiteral("confirmDescription"));
    CHECK(allow_dlg.timeout_ms() == ConfirmDialog::kDefaultTimeoutMs);
    CHECK(!allow_dlg.timed_out());

    allow_dlg.show();
    vctest_qt::pump_ms(20);
    allow_dlg.allow_button()->click();
    CHECK(allow_dlg.result() == QDialog::Accepted);
    CHECK(!allow_dlg.timed_out());

    ConfirmDialog deny_dlg("Run something risky");
    deny_dlg.show();
    vctest_qt::pump_ms(20);
    deny_dlg.deny_button()->click();
    CHECK(deny_dlg.result() == QDialog::Rejected);
    CHECK(!deny_dlg.timed_out());
}

TEST(confirm_dialog_timeout_denies) {
    ConfirmDialog dlg("Run something slow", 80);
    dlg.show();
    CHECK(vctest_qt::wait_until([&] { return dlg.timed_out(); }, 2000));
    CHECK(dlg.result() == QDialog::Rejected);
}

TEST(confirm_dialog_exec_allow_and_timeout) {
    QTimer clicker;
    clicker.setInterval(20);
    QObject::connect(&clicker, &QTimer::timeout, [&] {
        if (auto* d = qobject_cast<ConfirmDialog*>(QApplication::activeModalWidget())) {
            clicker.stop();
            d->allow_button()->click();
        }
    });
    clicker.start();
    const bool allowed = show_confirm_dialog("Run the test command", 2000);
    clicker.stop();
    CHECK(allowed);

    // No click: the dialog denies itself after the timeout.
    CHECK(show_confirm_dialog("Deny after timeout", 60) == false);
}

// ---------------------------------------------------------------------------------------------------- setup dialog

TEST(setup_dialog_progress_and_success) {
    SetupDialog dlg({Backend::Cpu});
    CHECK(!dlg.has_gpu_backend());
    CHECK(!dlg.skip_visible());

    bool done_called = false, done_ok = false;
    std::vector<Backend> unavailable_got;
    dlg.set_runner([](const std::vector<Backend>&, const provision::ProgressFn& progress,
                      const std::atomic<bool>* cancel, const std::atomic<bool>*) {
        provision::EnsureResult r;
        for (int i = 0; i <= 10; ++i) {
            if (cancel && cancel->load()) {
                r.error = "cancelled";
                return r;
            }
            progress("Downloading speech model...", i / 10.0);
        }
        r.ok = true;
        return r;
    });
    dlg.set_done_callback([&](bool ok, std::vector<Backend> u) {
        done_called = true;
        done_ok = ok;
        unavailable_got = std::move(u);
    });
    dlg.show();
    dlg.start();
    CHECK(vctest_qt::wait_until([&] { return done_called; }));
    CHECK(done_ok);
    CHECK(unavailable_got.empty());
    CHECK(!dlg.failed());
    CHECK(dlg.progress_permille() == 1000);
    CHECK(dlg.result() == QDialog::Accepted);
}

TEST(setup_dialog_failure_retry_and_skip) {
    SetupDialog dlg({Backend::Cpu, Backend::Cuda});
    CHECK(dlg.has_gpu_backend());
    CHECK(dlg.skip_visible());
    CHECK(!dlg.retry_visible());

    int attempts = 0;
    std::atomic<bool> skip_seen{false};
    bool done_called = false, done_ok = false;
    dlg.set_runner([&](const std::vector<Backend>&, const provision::ProgressFn& progress,
                       const std::atomic<bool>* cancel, const std::atomic<bool>* skip) {
        provision::EnsureResult r;
        ++attempts;
        if (skip && skip->load()) skip_seen.store(true);
        progress("Working", 0.5);
        if (cancel && cancel->load()) {
            r.error = "cancelled";
            return r;
        }
        if (attempts == 1) {
            r.ok = false;
            r.error = "network down";
            return r;
        }
        r.ok = true;
        return r;
    });
    dlg.set_done_callback([&](bool ok, std::vector<Backend>) {
        done_called = true;
        done_ok = ok;
    });
    dlg.show();
    dlg.start();
    CHECK(vctest_qt::wait_until([&] { return dlg.failed(); }));
    CHECK(dlg.status_text().contains(QStringLiteral("Setup failed")));
    CHECK(dlg.status_text().contains(QStringLiteral("network down")));
    CHECK(dlg.retry_visible());
    CHECK(dlg.progress_bar()->property("vcFailed").toBool());
    CHECK(!done_called);

    dlg.skip_gpu();
    CHECK(!dlg.skip_button()->isEnabled());

    dlg.retry();
    CHECK(vctest_qt::wait_until([&] { return done_called; }));
    CHECK(done_ok);
    CHECK(attempts == 2);
    CHECK(skip_seen.load());
    CHECK(!dlg.failed());
    CHECK(dlg.result() == QDialog::Accepted);
}

TEST(setup_dialog_reject_cancels_and_reports_failure) {
    SetupDialog dlg({Backend::Cpu, Backend::Cuda});
    std::atomic<bool> saw_cancel{false};
    dlg.set_runner([&](const std::vector<Backend>&, const provision::ProgressFn&, const std::atomic<bool>* cancel,
                       const std::atomic<bool>*) {
        provision::EnsureResult r;
        for (int i = 0; i < 500 && !(cancel && cancel->load()); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (cancel && cancel->load()) saw_cancel.store(true);
        r.ok = false;
        r.error = "cancelled";
        return r;
    });
    bool done_called = false, done_ok = true;
    dlg.set_done_callback([&](bool ok, std::vector<Backend>) {
        done_called = true;
        done_ok = ok;
    });
    dlg.show();
    dlg.start();
    vctest_qt::pump_ms(30);
    CHECK(dlg.is_working());
    dlg.reject();
    CHECK(vctest_qt::wait_until([&] { return done_called; }));
    CHECK(!done_ok);
    CHECK(saw_cancel.load());
    CHECK(!dlg.is_working());
}

TEST(setup_dialog_abort_is_silent) {
    SetupDialog dlg({Backend::Cpu});
    dlg.set_runner([](const std::vector<Backend>&, const provision::ProgressFn&, const std::atomic<bool>* cancel,
                      const std::atomic<bool>*) {
        provision::EnsureResult r;
        for (int i = 0; i < 500 && !(cancel && cancel->load()); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        r.ok = false;
        r.error = "cancelled";
        return r;
    });
    int done_calls = 0;
    dlg.set_done_callback([&](bool, std::vector<Backend>) { ++done_calls; });
    dlg.show();
    dlg.start();
    vctest_qt::pump_ms(30);
    dlg.abort();
    vctest_qt::pump_ms(30);
    CHECK(done_calls == 0);
    CHECK(!dlg.is_working());
    CHECK(!dlg.isVisible());
}
