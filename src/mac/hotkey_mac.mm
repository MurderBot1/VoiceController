// macOS global push-to-talk listener built on a CGEventTap (session tap on a dedicated thread with its own CFRunLoop).
// - Detects any key (ANSI/ISO/keypad/function) and mouse button, including modifier-only bindings.
// - Swallows matched events when Binding::suppress is set; never swallows plain left/right clicks outside bindings or
//   while capture is idle.
// - Capture mode returns the next key/mouse button (Escape cancels, left/right clicks pass through, 15 s timeout).
// - replay() posts synthetic events carrying kCGEventSourceUserData = kReplayMarker; the tap ignores them.
// Event matching lives in hotkey_mac_keys.h (MacHotkeyMatcher); this file only translates CGEvent <-> MacInputEvent.
#include <ApplicationServices/ApplicationServices.h>
#include <CoreFoundation/CoreFoundation.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "mac/hotkey_mac_keys.h"
#include "mac/permissions_mac.h"
#include "platform/hotkey.h"

namespace vc::platform {
namespace {

constexpr int64_t kReplayMarker = 0x56434B4D;  // "VCKM"
constexpr auto kCaptureTimeout = std::chrono::seconds(15);

// Device-side modifier bits (IOKit NX_DEVICExxxKEYMASK) carried in CGEventFlags for flagsChanged events.
constexpr CGEventFlags kDeviceLeftCtrl = 0x00000001;
constexpr CGEventFlags kDeviceLeftShift = 0x00000002;
constexpr CGEventFlags kDeviceRightShift = 0x00000004;
constexpr CGEventFlags kDeviceLeftMeta = 0x00000008;
constexpr CGEventFlags kDeviceRightMeta = 0x00000010;
constexpr CGEventFlags kDeviceLeftAlt = 0x00000020;
constexpr CGEventFlags kDeviceRightAlt = 0x00000040;
constexpr CGEventFlags kDeviceRightCtrl = 0x00002000;

unsigned modifiers_from_flags(CGEventFlags f) {
    unsigned m = 0;
    if (f & kCGEventFlagMaskControl) m |= kModCtrl;
    if (f & kCGEventFlagMaskShift) m |= kModShift;
    if (f & kCGEventFlagMaskAlternate) m |= kModAlt;
    if (f & kCGEventFlagMaskCommand) m |= kModMeta;
    return m;
}

// True when the specific left/right modifier identified by `keycode` is currently held.
bool modifier_is_pressed(int keycode, CGEventFlags f) {
    switch (keycode) {
        case 59: return (f & kDeviceLeftCtrl) != 0;
        case 62: return (f & kDeviceRightCtrl) != 0;
        case 56: return (f & kDeviceLeftShift) != 0;
        case 60: return (f & kDeviceRightShift) != 0;
        case 58: return (f & kDeviceLeftAlt) != 0;
        case 61: return (f & kDeviceRightAlt) != 0;
        case 55: return (f & kDeviceLeftMeta) != 0;
        case 54: return (f & kDeviceRightMeta) != 0;
        default: return false;
    }
}

void post_marked(CGEventRef ev) {
    if (!ev) return;
    CGEventSetIntegerValueField(ev, kCGEventSourceUserData, kReplayMarker);
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
}

class MacHotkeyListener : public HotkeyListener {
public:
    MacHotkeyListener() = default;
    ~MacHotkeyListener() override { stop(); }

    bool start(Callback cb, std::string* error) override {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (running_) return true;
        }
        mac::PermissionStatus perms = mac::check_permissions();
        if (!perms.ok()) {
            if (error) *error = mac::permission_problem_text(perms.accessibility, perms.input_monitoring);
            return false;
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            cb_ = std::move(cb);
        }
        {
            std::lock_guard<std::mutex> lk(start_mu_);
            start_done_ = false;
            start_ok_ = false;
            start_error_.clear();
        }
        stop_requested_ = false;
        thread_ = std::thread(&MacHotkeyListener::thread_main, this);

        std::unique_lock<std::mutex> lk(start_mu_);
        start_cv_.wait_for(lk, std::chrono::seconds(5), [this] { return start_done_; });
        if (start_done_ && start_ok_) return true;

        std::string msg = start_done_ ? start_error_ : "timed out starting the macOS event tap";
        lk.unlock();
        stop();
        {
            std::lock_guard<std::mutex> k(mu_);
            cb_ = nullptr;
        }
        if (error) *error = msg;
        return false;
    }

    void stop() override {
        stop_requested_ = true;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (run_loop_) CFRunLoopStop(run_loop_);
        }
        if (thread_.joinable()) thread_.join();
        std::function<void(const Binding&)> capture_cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            running_ = false;
            cb_ = nullptr;
            if (capture_active_) {
                capture_active_ = false;
                matcher_.cancel_capture();
                capture_cb = std::move(capture_cb_);
                capture_cb_ = nullptr;
            }
        }
        if (capture_cb) capture_cb(Binding{});
    }

    void set_bindings(const std::vector<Binding>& bindings) override {
        std::lock_guard<std::mutex> lk(mu_);
        matcher_.set_bindings(bindings);
    }

    void capture(std::function<void(const Binding&)> cb) override {
        bool cancel_now = false;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!running_) {
                cancel_now = true;
            } else {
                matcher_.begin_capture();
                capture_cb_ = std::move(cb);
                capture_active_ = true;
                capture_start_ = std::chrono::steady_clock::now();
            }
        }
        if (cancel_now && cb) cb(Binding{});
    }

    void cancel_capture() override {
        std::function<void(const Binding&)> capture_cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!capture_active_) return;
            capture_active_ = false;
            matcher_.cancel_capture();
            capture_cb = std::move(capture_cb_);
            capture_cb_ = nullptr;
        }
        if (capture_cb) capture_cb(Binding{});
    }

    void replay(const Binding& b) override {
        if (b.kind == Binding::Kind::Mouse) {
            int cg = mac::cg_button_for_mouse(b.mouse_button);
            if (cg < 0 || cg > 4) return;
            CGEventRef loc_ev = CGEventCreate(nullptr);
            CGPoint pt = loc_ev ? CGEventGetLocation(loc_ev) : CGPointMake(0, 0);
            if (loc_ev) CFRelease(loc_ev);
            CGEventType down_type = kCGEventOtherMouseDown;
            CGEventType up_type = kCGEventOtherMouseUp;
            if (b.mouse_button == 1) {
                down_type = kCGEventLeftMouseDown;
                up_type = kCGEventLeftMouseUp;
            } else if (b.mouse_button == 2) {
                down_type = kCGEventRightMouseDown;
                up_type = kCGEventRightMouseUp;
            }
            post_marked(CGEventCreateMouseEvent(nullptr, down_type, pt, static_cast<CGMouseButton>(cg)));
            post_marked(CGEventCreateMouseEvent(nullptr, up_type, pt, static_cast<CGMouseButton>(cg)));
        } else if (b.kind == Binding::Kind::Key) {
            int kc = mac::keycode_for_name(b.key);
            if (kc < 0) return;
            CGEventRef down = CGEventCreateKeyboardEvent(nullptr, static_cast<CGKeyCode>(kc), true);
            CGEventRef up = CGEventCreateKeyboardEvent(nullptr, static_cast<CGKeyCode>(kc), false);
            post_marked(down);
            post_marked(up);
        }
    }

    std::string permission_problem() const override {
        mac::PermissionStatus perms = mac::check_permissions();
        return mac::permission_problem_text(perms.accessibility, perms.input_monitoring);
    }

private:
    void finish_start(bool ok, const std::string& error) {
        {
            std::lock_guard<std::mutex> lk(start_mu_);
            start_done_ = true;
            start_ok_ = ok;
            start_error_ = error;
        }
        start_cv_.notify_all();
    }

    static CGEventRef tap_callback(CGEventTapProxy, CGEventType type, CGEventRef event, void* refcon) {
        return static_cast<MacHotkeyListener*>(refcon)->on_event(type, event);
    }

    static void timer_callback(CFRunLoopTimerRef, void* info) { static_cast<MacHotkeyListener*>(info)->on_timer(); }

    void on_timer() {
        std::function<void(const Binding&)> capture_cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!capture_active_) return;
            if (std::chrono::steady_clock::now() - capture_start_ < kCaptureTimeout) return;
            capture_active_ = false;
            matcher_.cancel_capture();
            capture_cb = std::move(capture_cb_);
            capture_cb_ = nullptr;
        }
        if (capture_cb) capture_cb(Binding{});
    }

    CGEventRef on_event(CGEventType type, CGEventRef event) {
        if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
            // The equivalent of a Windows hook being removed: re-enable the tap so the listener survives sleep/wake.
            if (tap_) CGEventTapEnable(tap_, true);
            return event;
        }
        if (!event) return event;
        if (CGEventGetIntegerValueField(event, kCGEventSourceUserData) == kReplayMarker) return event;

        mac::MacInputEvent in;
        CGEventFlags flags = CGEventGetFlags(event);
        in.modifiers = modifiers_from_flags(flags);
        switch (type) {
            case kCGEventKeyDown:
            case kCGEventKeyUp:
                in.type = type == kCGEventKeyDown ? mac::MacInputEvent::Type::KeyDown : mac::MacInputEvent::Type::KeyUp;
                in.keycode = static_cast<int>(CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode));
                in.autorepeat =
                    type == kCGEventKeyDown && CGEventGetIntegerValueField(event, kCGKeyboardEventAutorepeat) != 0;
                break;
            case kCGEventFlagsChanged:
                in.type = mac::MacInputEvent::Type::FlagsChanged;
                in.keycode = static_cast<int>(CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode));
                in.pressed = modifier_is_pressed(in.keycode, flags);
                break;
            case kCGEventLeftMouseDown:
            case kCGEventLeftMouseUp:
                in.type = type == kCGEventLeftMouseDown ? mac::MacInputEvent::Type::MouseDown
                                                        : mac::MacInputEvent::Type::MouseUp;
                in.mouse_button = 1;
                break;
            case kCGEventRightMouseDown:
            case kCGEventRightMouseUp:
                in.type = type == kCGEventRightMouseDown ? mac::MacInputEvent::Type::MouseDown
                                                         : mac::MacInputEvent::Type::MouseUp;
                in.mouse_button = 2;
                break;
            case kCGEventOtherMouseDown:
            case kCGEventOtherMouseUp:
                in.type = type == kCGEventOtherMouseDown ? mac::MacInputEvent::Type::MouseDown
                                                         : mac::MacInputEvent::Type::MouseUp;
                in.mouse_button = mac::mouse_button_for_cg(
                    static_cast<int>(CGEventGetIntegerValueField(event, kCGMouseEventButtonNumber)));
                break;
            default:
                return event;
        }

        bool swallow = false;
        std::vector<std::pair<bool, Binding>> events;
        std::function<void(const Binding&)> capture_cb;
        Binding captured;
        bool has_capture = false;
        Callback cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto outcomes = matcher_.process(in);
            for (auto& o : outcomes) {
                if (o.suppress) swallow = true;
                if (o.event) events.emplace_back(o.down, o.which);
                if (o.captured) {
                    has_capture = true;
                    captured = o.captured_binding;
                    capture_active_ = false;
                    capture_cb = std::move(capture_cb_);
                    capture_cb_ = nullptr;
                }
            }
            if (!events.empty()) cb = cb_;
        }
        // Callbacks are invoked without holding the lock (they may call set_bindings/capture/replay).
        for (auto& e : events)
            if (cb) cb(e.first, e.second);
        if (has_capture && capture_cb) capture_cb(captured);
        return swallow ? nullptr : event;
    }

    void thread_main() {
        CFRunLoopRef loop = CFRunLoopGetCurrent();
        CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp) |
                           CGEventMaskBit(kCGEventFlagsChanged) | CGEventMaskBit(kCGEventOtherMouseDown) |
                           CGEventMaskBit(kCGEventOtherMouseUp) | CGEventMaskBit(kCGEventLeftMouseDown) |
                           CGEventMaskBit(kCGEventLeftMouseUp) | CGEventMaskBit(kCGEventRightMouseDown) |
                           CGEventMaskBit(kCGEventRightMouseUp);

        // kCGEventTapOptionDefault is required for suppression and for swallowing captured events. The listener is
        // started only when both Accessibility and Input Monitoring are granted (see start()).
        CFMachPortRef tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask,
                                             &MacHotkeyListener::tap_callback, this);
        if (!tap) {
            mac::PermissionStatus perms = mac::check_permissions();
            std::string msg = mac::permission_problem_text(perms.accessibility, perms.input_monitoring);
            if (msg.empty())
                msg = "could not create the macOS event tap (is Accessibility permission granted to VoiceController?)";
            finish_start(false, msg);
            return;
        }
        CFRunLoopSourceRef source = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0);
        if (!source) {
            CFRelease(tap);
            finish_start(false, "could not create a run loop source for the macOS event tap");
            return;
        }
        CFRunLoopTimerContext timer_ctx = {0, this, nullptr, nullptr, nullptr};
        CFRunLoopTimerRef timer = CFRunLoopTimerCreate(kCFAllocatorDefault, CFAbsoluteTimeGetCurrent() + 0.25, 0.25, 0,
                                                       0, &MacHotkeyListener::timer_callback, &timer_ctx);
        {
            std::lock_guard<std::mutex> lk(mu_);
            tap_ = tap;
            run_loop_ = loop;
            running_ = true;
        }
        CFRunLoopAddSource(loop, source, kCFRunLoopCommonModes);
        if (timer) CFRunLoopAddTimer(loop, timer, kCFRunLoopCommonModes);
        CGEventTapEnable(tap, true);
        finish_start(true, {});

        if (!stop_requested_) CFRunLoopRun();

        {
            std::lock_guard<std::mutex> lk(mu_);
            tap_ = nullptr;
            run_loop_ = nullptr;
            running_ = false;
            cb_ = nullptr;
        }
        if (timer) {
            CFRunLoopRemoveTimer(loop, timer, kCFRunLoopCommonModes);
            CFRelease(timer);
        }
        CFRunLoopRemoveSource(loop, source, kCFRunLoopCommonModes);
        CFRelease(source);
        CGEventTapEnable(tap, false);
        CFRelease(tap);
    }

    std::mutex mu_;
    std::mutex start_mu_;
    std::condition_variable start_cv_;
    bool start_done_ = false;
    bool start_ok_ = false;
    std::string start_error_;

    std::thread thread_;
    std::atomic<bool> stop_requested_{false};
    bool running_ = false;
    CFMachPortRef tap_ = nullptr;
    CFRunLoopRef run_loop_ = nullptr;

    Callback cb_;
    mac::MacHotkeyMatcher matcher_;
    std::function<void(const Binding&)> capture_cb_;
    bool capture_active_ = false;
    std::chrono::steady_clock::time_point capture_start_{};
};

}  // namespace

std::unique_ptr<HotkeyListener> make_hotkey_listener() { return std::make_unique<MacHotkeyListener>(); }

}  // namespace vc::platform
