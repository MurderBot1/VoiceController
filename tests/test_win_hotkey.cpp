// Windows-only integration test for the low-level hook listener (input/win_hotkey.*).
// Safe to run on a real desktop: it never binds a key a user could plausibly press (only f23), the only injected
// events carry the replay marker (which the hooks must ignore), and replay is limited to the harmless f23 key.
#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

#include "input/win_hotkey.h"
#include "platform/hotkey.h"
#include "test.h"

using namespace vc::platform;

namespace {

void wait_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

Binding parse_binding(const std::string& s) {
    Binding b;
    CHECK(Binding::parse(s, &b));
    return b;
}

struct CaptureWait {
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    Binding binding;

    std::function<void(const Binding&)> callback() {
        return [this](const Binding& b) {
            std::lock_guard<std::mutex> lk(mu);
            binding = b;
            done = true;
            cv.notify_one();
        };
    }

    bool wait_for(int ms) {
        std::unique_lock<std::mutex> lk(mu);
        return cv.wait_for(lk, std::chrono::milliseconds(ms), [this] { return done; });
    }
};

}  // namespace

TEST(win_hotkey_listener_starts_and_stops) {
    auto l = make_hotkey_listener();
    CHECK(l != nullptr);
    std::atomic<int> fired{0};
    std::string err;
    const bool ok = l->start([&](bool, const Binding&) { ++fired; }, &err);
    if (err.empty()) err = "(no error text)";
    if (!ok) std::printf("  win_hotkey start failed: %s\n", err.c_str());
    CHECK(ok);
    Binding f23 = parse_binding("key:f23");
    f23.suppress = true;
    l->set_bindings({f23});
    wait_ms(50);
    CHECK(fired.load() == 0);
    l->stop();
    l->stop();  // idempotent
    CHECK(fired.load() == 0);
}

TEST(win_hotkey_marked_injected_events_are_ignored) {
    auto l = make_hotkey_listener();
    std::atomic<int> fired{0};
    std::string err;
    const bool ok = l->start([&](bool, const Binding&) { ++fired; }, &err);
    if (!ok) std::printf("  win_hotkey start failed: %s\n", err.c_str());
    CHECK(ok);
    Binding f23 = parse_binding("key:f23");
    f23.suppress = true;
    l->set_bindings({f23});
    wait_ms(50);

    // Injected F23 down/up carrying the replay marker must be ignored by the hooks.
    INPUT in[2] = {};
    for (int i = 0; i < 2; ++i) {
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = VK_F23;
        in[i].ki.wScan = static_cast<WORD>(MapVirtualKeyW(VK_F23, MAPVK_VK_TO_VSC));
        in[i].ki.dwFlags = i == 0 ? 0 : KEYEVENTF_KEYUP;
        in[i].ki.dwExtraInfo = vc::win_hotkey::kReplayMarker;
    }
    SendInput(2, in, sizeof(INPUT));
    wait_ms(150);
    CHECK(fired.load() == 0);

    // replay() also carries the marker, so replaying the bound key must not re-trigger push-to-talk.
    l->replay(f23);
    wait_ms(150);
    CHECK(fired.load() == 0);

    // replay of an invalid binding is a no-op.
    l->replay(Binding{});
    l->stop();
}

TEST(win_hotkey_capture_cancel_reports_invalid_binding) {
    auto l = make_hotkey_listener();
    std::string err;
    const bool ok = l->start([](bool, const Binding&) {}, &err);
    if (!ok) std::printf("  win_hotkey start failed: %s\n", err.c_str());
    CHECK(ok);

    CaptureWait cap;
    l->capture(cap.callback());
    wait_ms(50);
    l->cancel_capture();
    CHECK(cap.wait_for(2000));
    CHECK(!cap.binding.valid());
    // a second cancel is harmless and does not call the callback again
    l->cancel_capture();
    l->stop();
}

TEST(win_hotkey_capture_before_start_reports_invalid_binding) {
    auto l = make_hotkey_listener();
    CaptureWait cap;
    l->capture(cap.callback());
    CHECK(cap.done);
    CHECK(!cap.binding.valid());
    l->cancel_capture();
}
