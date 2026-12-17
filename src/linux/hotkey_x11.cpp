// Linux X11 global hotkey backend (A08 hotkey-linux): XInput2 raw key/button events for detection (works while any
// window is focused), XGrabKey/XGrabButton on the root window for suppression, XTest for replay and XGrabKeyboard
// during capture. Only compiled when X11 + XInput2 (libxi-dev) are found; otherwise the factory falls back to evdev.
#include <memory>
#include <string>
#include <vector>

#include "platform/hotkey.h"

#if defined(VC_HAVE_X11) && defined(VC_HAVE_XINPUT2)

#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/keysym.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#ifdef VC_HAVE_XTEST
#include <X11/extensions/XTest.h>
#endif
// Xlib defines None as a macro, which collides with Binding::Kind::None.
#ifdef None
#undef None
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

#include "linux/hotkey_linux_internal.h"

namespace vc::platform {
namespace linux_detail {

bool x11_backend_compiled() { return true; }

bool x11_display_reachable() {
    Display* d = XOpenDisplay(nullptr);
    if (!d) return false;
    XCloseDisplay(d);
    return true;
}

namespace {

constexpr auto kCaptureTimeout = std::chrono::seconds(15);

std::atomic<int> g_last_x_error{0};
int x_error_handler(Display*, XErrorEvent* e) {
    g_last_x_error.store(e->error_code);
    return 0;
}

unsigned mods_to_x11(unsigned mods) {
    unsigned m = 0;
    if (mods & kModCtrl) m |= ControlMask;
    if (mods & kModShift) m |= ShiftMask;
    if (mods & kModAlt) m |= Mod1Mask;
    if (mods & kModMeta) m |= Mod4Mask;
    return m;
}

// Lock masks: CapsLock (LockMask), NumLock (Mod2Mask), ScrollLock (Mod3Mask where mapped).
const unsigned kLockCombos[] = {
    0,
    LockMask,
    Mod2Mask,
    LockMask | Mod2Mask,
    Mod3Mask,
    LockMask | Mod3Mask,
    Mod2Mask | Mod3Mask,
    LockMask | Mod2Mask | Mod3Mask,
};

KeyCode keycode_for_canonical(Display* dpy, const std::string& key) {
    std::string symname = x11_keysym_name_for_canonical(key);
    if (symname.empty()) return 0;
    KeySym ks = XStringToKeysym(symname.c_str());
    if (ks == NoSymbol) return 0;
    return XKeysymToKeycode(dpy, ks);
}

std::string keycode_to_canonical(Display* dpy, KeyCode kc) {
    if (!kc) return {};
    KeySym ks = XkbKeycodeToKeysym(dpy, kc, 0, 0);
    const char* nm = ks != NoSymbol ? XKeysymToString(ks) : nullptr;
    std::string canon = canonical_from_x11_keysym_name(nm ? nm : "");
    if (!canon.empty()) return canon;
    // Numpad keys with NumLock off report KP_Home/KP_Up/... at level 0; level 1 gives KP_7 etc.
    ks = XkbKeycodeToKeysym(dpy, kc, 0, 1);
    nm = ks != NoSymbol ? XKeysymToString(ks) : nullptr;
    return canonical_from_x11_keysym_name(nm ? nm : "");
}

}  // namespace

class X11HotkeyListener : public HotkeyListener {
public:
    ~X11HotkeyListener() override { stop(); }

    bool start(Callback cb, std::string* error) override {
        if (started_) return true;
        cb_ = std::move(cb);

        static std::once_flag once;
        std::call_once(once, [] { XInitThreads(); });

        dpy_ = XOpenDisplay(nullptr);
        if (!dpy_) {
            if (error) *error = "cannot open X display (DISPLAY is not set or unreachable)";
            cb_ = nullptr;
            return false;
        }
        root_ = DefaultRootWindow(dpy_);

        int opcode = 0, event = 0, err = 0;
        if (!XQueryExtension(dpy_, "XInputExtension", &opcode, &event, &err)) {
            if (error) *error = "X server has no XInputExtension (XInput2 required)";
            XCloseDisplay(dpy_);
            dpy_ = nullptr;
            cb_ = nullptr;
            return false;
        }
        int major = 2, minor = 0;
        if (XIQueryVersion(dpy_, &major, &minor) != Success || major < 2) {
            if (error) *error = "X server does not support XInput2";
            XCloseDisplay(dpy_);
            dpy_ = nullptr;
            cb_ = nullptr;
            return false;
        }
        xi_opcode_ = opcode;

        XSetErrorHandler(x_error_handler);

        // Raw events for every device (XInput2). Only master devices generate the raw events.
        unsigned char mask_bits[XIMaskLen(XI_LASTEVENT)] = {};
        XISetMask(mask_bits, XI_RawKeyPress);
        XISetMask(mask_bits, XI_RawKeyRelease);
        XISetMask(mask_bits, XI_RawButtonPress);
        XISetMask(mask_bits, XI_RawButtonRelease);
        XIEventMask mask;
        mask.deviceid = XIAllMasterDevices;
        mask.mask_len = sizeof(mask_bits);
        mask.mask = mask_bits;
        XISelectEvents(dpy_, root_, &mask, 1);
        XSync(dpy_, False);

        if (pipe2_ok()) {
            running_.store(true);
            worker_ = std::thread([this] { run(); });
            started_ = true;
            return true;
        }
        if (error) *error = "could not create wake pipe";
        XCloseDisplay(dpy_);
        dpy_ = nullptr;
        cb_ = nullptr;
        return false;
    }

    void stop() override {
        if (!started_) return;
        running_.store(false);
        wake();
        if (worker_.joinable()) worker_.join();
        ungrabbing_all_ = true;
        ungrab_all();
        if (dpy_) {
            XCloseDisplay(dpy_);
            dpy_ = nullptr;
        }
        if (wake_pipe_[0] >= 0) ::close(wake_pipe_[0]);
        if (wake_pipe_[1] >= 0) ::close(wake_pipe_[1]);
        wake_pipe_[0] = wake_pipe_[1] = -1;
        cb_ = nullptr;
        started_ = false;
    }

    void set_bindings(const std::vector<Binding>& bindings) override {
        enqueue([this, bindings] { apply_bindings(bindings); });
    }
    void capture(std::function<void(const Binding&)> cb) override { enqueue([this, cb] { start_capture(cb); }); }
    void cancel_capture() override { enqueue([this] { finish_capture(true, Binding()); }); }
    void replay(const Binding& b) override { enqueue([this, b] { do_replay(b); }); }

    std::string permission_problem() const override {
        std::lock_guard<std::mutex> l(mu_);
        return grab_problems_;
    }

private:
    using Command = std::function<void()>;

    bool pipe2_ok() {
        if (::pipe(wake_pipe_) != 0) return false;
        for (int i = 0; i < 2; ++i) {
            int flags = fcntl(wake_pipe_[i], F_GETFL, 0);
            if (flags >= 0) fcntl(wake_pipe_[i], F_SETFL, flags | O_NONBLOCK);
            int fdflags = fcntl(wake_pipe_[i], F_GETFD, 0);
            if (fdflags >= 0) fcntl(wake_pipe_[i], F_SETFD, fdflags | FD_CLOEXEC);
        }
        return true;
    }

    void enqueue(Command c) {
        if (wake_pipe_[1] < 0) return;
        {
            std::lock_guard<std::mutex> l(mu_);
            commands_.push_back(std::move(c));
        }
        wake();
    }

    void wake() {
        if (wake_pipe_[1] >= 0) {
            char b = 1;
            ssize_t n = ::write(wake_pipe_[1], &b, 1);
            (void)n;
        }
    }

    void drain_commands() {
        std::deque<Command> local;
        {
            std::lock_guard<std::mutex> l(mu_);
            local.swap(commands_);
        }
        for (auto& c : local) c();
    }

    // ---------------------------------------------------------------------------------------------- grabs

    void ungrab_all() {
        if (!dpy_) return;
        for (const auto& g : grabbed_keys_) XUngrabKey(dpy_, g.keycode, g.mods, root_);
        for (const auto& g : grabbed_buttons_) XUngrabButton(dpy_, g.button, g.mods, root_);
        grabbed_keys_.clear();
        grabbed_buttons_.clear();
        XSync(dpy_, False);
    }

    struct GrabKey {
        KeyCode keycode;
        unsigned mods;
    };
    struct GrabButton {
        unsigned button;
        unsigned mods;
    };

    void apply_bindings(const std::vector<Binding>& bindings) {
        bindings_ = bindings;
        matcher_.set_bindings(bindings);
        regrab();
    }

    void regrab() {
        if (!dpy_) return;
        ungrab_all();
        if (ungrabbing_all_) return;
        std::string problems;
        for (const auto& b : bindings_) {
            if (!b.suppress) continue;
            if (b.kind == Binding::Kind::Key) {
                KeyCode kc = keycode_for_canonical(dpy_, b.key);
                if (!kc) continue;  // not present in the current keyboard mapping
                unsigned base = mods_to_x11(b.modifiers);
                for (unsigned lock : kLockCombos) {
                    unsigned full = base | lock;
                    g_last_x_error.store(0);
                    XGrabKey(dpy_, kc, full, root_, False, GrabModeAsync, GrabModeAsync);
                    XSync(dpy_, False);
                    int e = g_last_x_error.load();
                    if (e == BadAccess) {
                        if (problems.find(b.describe()) == std::string::npos)
                            problems += (problems.empty() ? "" : "; ") + b.describe() +
                                        ": key already grabbed by another app";
                        break;  // don't keep grabbing the remaining lock combos
                    }
                    if (e != 0) break;
                    grabbed_keys_.push_back({kc, full});
                }
            } else if (b.kind == Binding::Kind::Mouse) {
                unsigned btn = static_cast<unsigned>(x11_button_from_canonical_mouse(b.mouse_button));
                if (!btn) continue;
                for (unsigned lock : kLockCombos) {
                    g_last_x_error.store(0);
                    XGrabButton(dpy_, btn, lock, root_, False, ButtonPressMask | ButtonReleaseMask, GrabModeAsync,
                                GrabModeAsync, 0, 0);  // None cursor/window (None is a macro in Xlib)
                    XSync(dpy_, False);
                    int e = g_last_x_error.load();
                    if (e == BadAccess) {
                        if (problems.find(b.describe()) == std::string::npos)
                            problems += (problems.empty() ? "" : "; ") + b.describe() +
                                        ": button already grabbed by another app";
                        break;
                    }
                    if (e != 0) break;
                    grabbed_buttons_.push_back({btn, lock});
                }
            }
        }
        std::lock_guard<std::mutex> l(mu_);
        grab_problems_ = problems;
    }

    // ---------------------------------------------------------------------------------------------- capture

    void start_capture(std::function<void(const Binding&)> cb) {
        capture_cb_ = std::move(cb);
        capture_active_ = true;
        capture_.reset();
        capture_deadline_ = std::chrono::steady_clock::now() + kCaptureTimeout;
        int rc = XGrabKeyboard(dpy_, root_, False, GrabModeAsync, GrabModeAsync, CurrentTime);
        capture_keyboard_grabbed_ = (rc == GrabSuccess);
        XSync(dpy_, False);
    }

    void finish_capture(bool cancel, const Binding& result) {
        if (!capture_active_) return;
        capture_active_ = false;
        if (capture_keyboard_grabbed_) {
            XUngrabKeyboard(dpy_, CurrentTime);
            XSync(dpy_, False);
            capture_keyboard_grabbed_ = false;
        }
        auto cb = std::move(capture_cb_);
        capture_cb_ = nullptr;
        if (cb) cb(cancel ? Binding() : result);
    }

    // ---------------------------------------------------------------------------------------------- replay

    void do_replay(const Binding& b) {
#ifdef VC_HAVE_XTEST
        if (b.kind == Binding::Kind::None) return;
        replay_ignore_until_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
        if (b.kind == Binding::Kind::Key) {
            KeyCode kc = keycode_for_canonical(dpy_, b.key);
            if (!kc) return;
            KeyCode ctrl = keycode_for_canonical(dpy_, "leftctrl");
            KeyCode shift = keycode_for_canonical(dpy_, "leftshift");
            KeyCode alt = keycode_for_canonical(dpy_, "leftalt");
            KeyCode meta = keycode_for_canonical(dpy_, "leftmeta");
            std::vector<KeyCode> mods;
            if (b.modifiers & kModCtrl) mods.push_back(ctrl);
            if (b.modifiers & kModShift) mods.push_back(shift);
            if (b.modifiers & kModAlt) mods.push_back(alt);
            if (b.modifiers & kModMeta) mods.push_back(meta);

            // Temporarily release our passive grabs so the synthetic events are not swallowed by us.
            ungrab_all();
            for (KeyCode m : mods) if (m) XTestFakeKeyEvent(dpy_, m, True, CurrentTime);
            XTestFakeKeyEvent(dpy_, kc, True, CurrentTime);
            XTestFakeKeyEvent(dpy_, kc, False, CurrentTime);
            for (auto it = mods.rbegin(); it != mods.rend(); ++it) if (*it) XTestFakeKeyEvent(dpy_, *it, False, CurrentTime);
            XSync(dpy_, False);
            regrab();
        } else if (b.kind == Binding::Kind::Mouse) {
            unsigned btn = static_cast<unsigned>(x11_button_from_canonical_mouse(b.mouse_button));
            if (!btn) return;
            ungrab_all();
            XTestFakeButtonEvent(dpy_, btn, True, CurrentTime);
            XTestFakeButtonEvent(dpy_, btn, False, CurrentTime);
            XSync(dpy_, False);
            regrab();
        }
#else
        (void)b;
#endif
    }

    // ---------------------------------------------------------------------------------------------- event loop

    void run() {
        pollfd fds[2];
        fds[0].fd = ConnectionNumber(dpy_);
        fds[0].events = POLLIN;
        fds[1].fd = wake_pipe_[0];
        fds[1].events = POLLIN;

        while (running_.load()) {
            int timeout_ms = 200;
            if (capture_active_) {
                auto now = std::chrono::steady_clock::now();
                if (now >= capture_deadline_) {
                    finish_capture(true, Binding());
                } else {
                    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(capture_deadline_ - now).count();
                    timeout_ms = static_cast<int>(std::max<long long>(1, std::min<long long>(ms, 200)));
                }
            }
            fds[0].revents = 0;
            fds[1].revents = 0;
            int rc = poll(fds, 2, timeout_ms);
            if (rc < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (fds[1].revents & POLLIN) {
                char buf[64];
                while (::read(wake_pipe_[0], buf, sizeof(buf)) > 0) {}
                drain_commands();
            }
            if (fds[0].revents & (POLLIN | POLLHUP)) {
                while (running_.load() && XPending(dpy_) > 0) {
                    XEvent xev;
                    XNextEvent(dpy_, &xev);
                    handle_event(xev);
                }
            }
        }
    }

    void handle_event(XEvent& xev) {
        if (xev.type == GenericEvent && xev.xcookie.extension == xi_opcode_) {
            if (!XGetEventData(dpy_, &xev.xcookie)) return;
            handle_raw(xev.xcookie.evtype, static_cast<XIRawEvent*>(xev.xcookie.data));
            XFreeEventData(dpy_, &xev.xcookie);
            return;
        }
        switch (xev.type) {
            case KeyPress:
            case KeyRelease: {
                if (capture_active_ && capture_keyboard_grabbed_) {
                    // All keys arrive here because of the active keyboard grab (and are swallowed by it).
                    KeyCode kc = xev.xkey.keycode;
                    std::string key = keycode_to_canonical(dpy_, kc);
                    if (key.empty()) return;
                    InputEvent ie;
                    ie.key = key;
                    ie.down = xev.type == KeyPress;
                    Binding result;
                    if (capture_.on_event(ie, &result)) finish_capture(false, result);
                }
                // Otherwise these come from our passive XGrabKey grabs: swallow them. The raw press event
                // drove the down callback, but X servers do not deliver XI_RawKeyRelease for grabbed keys,
                // so the grabbed core KeyRelease drives the up callback.
                if (xev.type == KeyRelease) {
                    // Ignore the release half of an X11 auto-repeat pair (Release+Press with the same time).
                    if (XPending(dpy_) > 0) {
                        XEvent next;
                        XPeekEvent(dpy_, &next);
                        if (next.type == KeyPress && next.xkey.keycode == xev.xkey.keycode &&
                            next.xkey.time == xev.xkey.time)
                            return;
                    }
                    std::string key = keycode_to_canonical(dpy_, xev.xkey.keycode);
                    if (key.empty()) return;
                    InputEvent ie;
                    ie.key = key;
                    ie.down = false;
                    MatchAction act = matcher_.on_event(ie);
                    if (act.emit && cb_) cb_(act.down, act.binding);
                }
                return;
            }
            case ButtonPress:
            case ButtonRelease: {
                // Grabbed suppression mouse button: swallow. The raw press drove the down callback; as with keys,
                // X servers do not deliver XI_RawButtonRelease for grabbed buttons, so the grabbed core release
                // drives the up callback.
                if (xev.type == ButtonRelease) {
                    int canonical = canonical_mouse_from_x11_button(static_cast<int>(xev.xbutton.button));
                    if (!canonical) return;
                    InputEvent ie;
                    ie.mouse = true;
                    ie.mouse_button = canonical;
                    ie.down = false;
                    MatchAction act = matcher_.on_event(ie);
                    if (act.emit && cb_) cb_(act.down, act.binding);
                }
                return;
            }
            case MappingNotify:
                XRefreshKeyboardMapping(&xev.xmapping);
                regrab();
                return;
            default:
                return;
        }
    }

    void handle_raw(int evtype, XIRawEvent* raw) {
        if (!raw) return;
        if (std::chrono::steady_clock::now() < replay_ignore_until_) return;

        if (evtype == XI_RawKeyPress || evtype == XI_RawKeyRelease) {
            InputEvent ie;
            ie.mouse = false;
            ie.key = keycode_to_canonical(dpy_, static_cast<KeyCode>(raw->detail));
            if (ie.key.empty()) return;
            ie.down = (evtype == XI_RawKeyPress);
            if (capture_active_ && capture_keyboard_grabbed_) return;  // handled from grabbed core events
            if (capture_active_) {
                Binding result;
                if (capture_.on_event(ie, &result)) finish_capture(false, result);
                return;
            }
            MatchAction act = matcher_.on_event(ie);
            if (act.emit && cb_) cb_(act.down, act.binding);
            return;
        }
        if (evtype == XI_RawButtonPress || evtype == XI_RawButtonRelease) {
            int canonical = canonical_mouse_from_x11_button(static_cast<int>(raw->detail));
            if (!canonical) return;
            InputEvent ie;
            ie.mouse = true;
            ie.mouse_button = canonical;
            ie.down = (evtype == XI_RawButtonPress);
            if (capture_active_) {
                Binding result;
                if (ie.down && capture_.on_event(ie, &result)) finish_capture(false, result);
                return;
            }
            MatchAction act = matcher_.on_event(ie);
            if (act.emit && cb_) cb_(act.down, act.binding);
        }
    }

    Display* dpy_ = nullptr;
    Window root_ = 0;
    int xi_opcode_ = 0;
    std::thread worker_;
    std::atomic<bool> running_{false};
    bool started_ = false;
    bool ungrabbing_all_ = false;
    int wake_pipe_[2] = {-1, -1};
    mutable std::mutex mu_;
    std::deque<Command> commands_;
    std::string grab_problems_;

    Callback cb_;
    BindingMatcher matcher_;
    CaptureSession capture_;
    std::vector<Binding> bindings_;
    std::vector<GrabKey> grabbed_keys_;
    std::vector<GrabButton> grabbed_buttons_;

    std::function<void(const Binding&)> capture_cb_;
    bool capture_active_ = false;
    bool capture_keyboard_grabbed_ = false;
    std::chrono::steady_clock::time_point capture_deadline_;
    std::chrono::steady_clock::time_point replay_ignore_until_{};
};

}  // namespace linux_detail

namespace linux_detail {

std::unique_ptr<HotkeyListener> make_x11_listener() { return std::make_unique<X11HotkeyListener>(); }

}  // namespace linux_detail
}  // namespace vc::platform

#else  // !VC_HAVE_X11 || !VC_HAVE_XINPUT2

namespace vc::platform {
namespace linux_detail {

bool x11_backend_compiled() { return false; }
bool x11_display_reachable() { return false; }
std::unique_ptr<HotkeyListener> make_x11_listener() { return nullptr; }

}  // namespace linux_detail
}  // namespace vc::platform

#endif
