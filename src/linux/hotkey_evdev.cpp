// Linux evdev global hotkey backend (A08 hotkey-linux): fallback for Wayland / X11-less sessions.
// Reads /dev/input/event* devices with epoll, discovers hotplug with inotify on /dev/input. Suppression on evdev never
// uses EVIOCGRAB unless the user explicitly opts in with VC_EVDEV_SUPPRESS=1; then all monitored devices are grabbed
// and their events are forwarded through a uinput passthrough device, except the hotkey events themselves.
// replay() injects a short tap through uinput.
#include <memory>
#include <string>
#include <vector>

#include "platform/hotkey.h"

#if defined(__linux__)

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

#include "linux/hotkey_linux_internal.h"

namespace vc::platform {
namespace linux_detail {

// ---------------------------------------------------------------------------------------------------- pure mapping

namespace {

int letter_code(char c) {
    switch (c) {
        case 'a': return KEY_A; case 'b': return KEY_B; case 'c': return KEY_C; case 'd': return KEY_D;
        case 'e': return KEY_E; case 'f': return KEY_F; case 'g': return KEY_G; case 'h': return KEY_H;
        case 'i': return KEY_I; case 'j': return KEY_J; case 'k': return KEY_K; case 'l': return KEY_L;
        case 'm': return KEY_M; case 'n': return KEY_N; case 'o': return KEY_O; case 'p': return KEY_P;
        case 'q': return KEY_Q; case 'r': return KEY_R; case 's': return KEY_S; case 't': return KEY_T;
        case 'u': return KEY_U; case 'v': return KEY_V; case 'w': return KEY_W; case 'x': return KEY_X;
        case 'y': return KEY_Y; case 'z': return KEY_Z;
        default: return 0;
    }
}

int digit_code(char c) {
    static const int kDigit[10] = {KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9};
    if (c < '0' || c > '9') return 0;
    return kDigit[c - '0'];
}

}  // namespace

EvdevMapping evdev_map_code(int code) {
    EvdevMapping m;
    switch (code) {
        case BTN_LEFT: m.valid = true; m.mouse = true; m.mouse_button = 1; return m;
        case BTN_RIGHT: m.valid = true; m.mouse = true; m.mouse_button = 2; return m;
        case BTN_MIDDLE: m.valid = true; m.mouse = true; m.mouse_button = 3; return m;
        case BTN_SIDE: m.valid = true; m.mouse = true; m.mouse_button = 4; return m;
        case BTN_EXTRA: m.valid = true; m.mouse = true; m.mouse_button = 5; return m;
        default: break;
    }
    // evdev scancode layout: KEY_Q..KEY_P, KEY_A..KEY_L, KEY_Z..KEY_M, KEY_1..KEY_0.
    if (code >= KEY_Q && code <= KEY_P) {
        static const char kQwerty[] = "qwertyuiop";
        m.valid = true;
        m.key = std::string(1, kQwerty[code - KEY_Q]);
        return m;
    }
    if (code >= KEY_A && code <= KEY_L) {
        static const char kHome[] = "asdfghjkl";
        m.valid = true;
        m.key = std::string(1, kHome[code - KEY_A]);
        return m;
    }
    if (code >= KEY_Z && code <= KEY_M) {
        static const char kBottom[] = "zxcvbnm";
        m.valid = true;
        m.key = std::string(1, kBottom[code - KEY_Z]);
        return m;
    }
    if (code >= KEY_1 && code <= KEY_0) {
        static const char kDigits[] = "1234567890";
        m.valid = true;
        m.key = std::string(1, kDigits[code - KEY_1]);
        return m;
    }
    switch (code) {
        case KEY_F1: m.valid = true; m.key = "f1"; return m;
        case KEY_F2: m.valid = true; m.key = "f2"; return m;
        case KEY_F3: m.valid = true; m.key = "f3"; return m;
        case KEY_F4: m.valid = true; m.key = "f4"; return m;
        case KEY_F5: m.valid = true; m.key = "f5"; return m;
        case KEY_F6: m.valid = true; m.key = "f6"; return m;
        case KEY_F7: m.valid = true; m.key = "f7"; return m;
        case KEY_F8: m.valid = true; m.key = "f8"; return m;
        case KEY_F9: m.valid = true; m.key = "f9"; return m;
        case KEY_F10: m.valid = true; m.key = "f10"; return m;
        case KEY_F11: m.valid = true; m.key = "f11"; return m;
        case KEY_F12: m.valid = true; m.key = "f12"; return m;
        case KEY_F13: m.valid = true; m.key = "f13"; return m;
        case KEY_F14: m.valid = true; m.key = "f14"; return m;
        case KEY_F15: m.valid = true; m.key = "f15"; return m;
        case KEY_F16: m.valid = true; m.key = "f16"; return m;
        case KEY_F17: m.valid = true; m.key = "f17"; return m;
        case KEY_F18: m.valid = true; m.key = "f18"; return m;
        case KEY_F19: m.valid = true; m.key = "f19"; return m;
        case KEY_F20: m.valid = true; m.key = "f20"; return m;
        case KEY_F21: m.valid = true; m.key = "f21"; return m;
        case KEY_F22: m.valid = true; m.key = "f22"; return m;
        case KEY_F23: m.valid = true; m.key = "f23"; return m;
        case KEY_F24: m.valid = true; m.key = "f24"; return m;
        default: break;
    }
    switch (code) {
        case KEY_KP0: m.valid = true; m.key = "numpad0"; return m;
        case KEY_KP1: m.valid = true; m.key = "numpad1"; return m;
        case KEY_KP2: m.valid = true; m.key = "numpad2"; return m;
        case KEY_KP3: m.valid = true; m.key = "numpad3"; return m;
        case KEY_KP4: m.valid = true; m.key = "numpad4"; return m;
        case KEY_KP5: m.valid = true; m.key = "numpad5"; return m;
        case KEY_KP6: m.valid = true; m.key = "numpad6"; return m;
        case KEY_KP7: m.valid = true; m.key = "numpad7"; return m;
        case KEY_KP8: m.valid = true; m.key = "numpad8"; return m;
        case KEY_KP9: m.valid = true; m.key = "numpad9"; return m;
        default: break;
    }
    switch (code) {
        case KEY_SPACE: m.key = "space"; break;
        case KEY_ENTER: m.key = "enter"; break;
        case KEY_TAB: m.key = "tab"; break;
        case KEY_ESC: m.key = "escape"; break;
        case KEY_BACKSPACE: m.key = "backspace"; break;
        case KEY_CAPSLOCK: m.key = "capslock"; break;
        case KEY_LEFT: m.key = "left"; break;
        case KEY_RIGHT: m.key = "right"; break;
        case KEY_UP: m.key = "up"; break;
        case KEY_DOWN: m.key = "down"; break;
        case KEY_HOME: m.key = "home"; break;
        case KEY_END: m.key = "end"; break;
        case KEY_PAGEUP: m.key = "pageup"; break;
        case KEY_PAGEDOWN: m.key = "pagedown"; break;
        case KEY_INSERT: m.key = "insert"; break;
        case KEY_DELETE: m.key = "delete"; break;
        case KEY_LEFTCTRL: m.key = "leftctrl"; break;
        case KEY_RIGHTCTRL: m.key = "rightctrl"; break;
        case KEY_LEFTSHIFT: m.key = "leftshift"; break;
        case KEY_RIGHTSHIFT: m.key = "rightshift"; break;
        case KEY_LEFTALT: m.key = "leftalt"; break;
        case KEY_RIGHTALT: m.key = "rightalt"; break;
        case KEY_LEFTMETA: m.key = "leftmeta"; break;
        case KEY_RIGHTMETA: m.key = "rightmeta"; break;
        case KEY_KPPLUS: m.key = "numpadadd"; break;
        case KEY_KPMINUS: m.key = "numpadsubtract"; break;
        case KEY_KPASTERISK: m.key = "numpadmultiply"; break;
        case KEY_KPSLASH: m.key = "numpaddivide"; break;
        case KEY_KPDOT: m.key = "numpaddecimal"; break;
        case KEY_KPENTER: m.key = "numpadenter"; break;
        case KEY_MINUS: m.key = "minus"; break;
        case KEY_EQUAL: m.key = "equals"; break;
        case KEY_COMMA: m.key = "comma"; break;
        case KEY_DOT: m.key = "period"; break;
        case KEY_SLASH: m.key = "slash"; break;
        case KEY_BACKSLASH: m.key = "backslash"; break;
        case KEY_SEMICOLON: m.key = "semicolon"; break;
        case KEY_APOSTROPHE: m.key = "quote"; break;
        case KEY_LEFTBRACE: m.key = "leftbracket"; break;
        case KEY_RIGHTBRACE: m.key = "rightbracket"; break;
        case KEY_GRAVE: m.key = "grave"; break;
        case KEY_SYSRQ: m.key = "printscreen"; break;
        case KEY_SCROLLLOCK: m.key = "scrolllock"; break;
        case KEY_PAUSE: m.key = "pause"; break;
        case KEY_COMPOSE:
        case KEY_MENU: m.key = "menu"; break;
        default: break;
    }
    m.valid = !m.key.empty();
    return m;
}

int evdev_code_for_canonical(const std::string& key) {
    if (key.size() == 1) {
        char c = key[0];
        if (c >= 'a' && c <= 'z') return letter_code(c);
        if (c >= '0' && c <= '9') return digit_code(c);
        return 0;
    }
    if (key.size() >= 2 && key.size() <= 3 && key[0] == 'f') {
        int n = 0;
        bool digits = true;
        for (size_t i = 1; i < key.size(); ++i) {
            if (key[i] < '0' || key[i] > '9') digits = false;
            else n = n * 10 + (key[i] - '0');
        }
        if (digits && n >= 1 && n <= 24) {
            static const int kF[25] = {0,          KEY_F1,  KEY_F2,  KEY_F3,  KEY_F4,  KEY_F5,  KEY_F6,  KEY_F7,  KEY_F8,
                                       KEY_F9,     KEY_F10, KEY_F11, KEY_F12, KEY_F13, KEY_F14, KEY_F15, KEY_F16, KEY_F17,
                                       KEY_F18,    KEY_F19, KEY_F20, KEY_F21, KEY_F22, KEY_F23, KEY_F24};
            return kF[n];
        }
    }
    if (key.size() == 7 && key.compare(0, 6, "numpad") == 0 && key[6] >= '0' && key[6] <= '9') {
        static const int kKp[10] = {KEY_KP0, KEY_KP1, KEY_KP2, KEY_KP3, KEY_KP4,
                                    KEY_KP5, KEY_KP6, KEY_KP7, KEY_KP8, KEY_KP9};
        return kKp[key[6] - '0'];
    }

    static const std::pair<const char*, int> kKeys[] = {
        {"space", KEY_SPACE}, {"enter", KEY_ENTER}, {"tab", KEY_TAB}, {"escape", KEY_ESC},
        {"backspace", KEY_BACKSPACE}, {"capslock", KEY_CAPSLOCK},
        {"left", KEY_LEFT}, {"right", KEY_RIGHT}, {"up", KEY_UP}, {"down", KEY_DOWN},
        {"home", KEY_HOME}, {"end", KEY_END}, {"pageup", KEY_PAGEUP}, {"pagedown", KEY_PAGEDOWN},
        {"insert", KEY_INSERT}, {"delete", KEY_DELETE},
        {"leftctrl", KEY_LEFTCTRL}, {"rightctrl", KEY_RIGHTCTRL},
        {"leftshift", KEY_LEFTSHIFT}, {"rightshift", KEY_RIGHTSHIFT},
        {"leftalt", KEY_LEFTALT}, {"rightalt", KEY_RIGHTALT},
        {"leftmeta", KEY_LEFTMETA}, {"rightmeta", KEY_RIGHTMETA},
        {"numpadadd", KEY_KPPLUS}, {"numpadsubtract", KEY_KPMINUS}, {"numpadmultiply", KEY_KPASTERISK},
        {"numpaddivide", KEY_KPSLASH}, {"numpaddecimal", KEY_KPDOT}, {"numpadenter", KEY_KPENTER},
        {"minus", KEY_MINUS}, {"equals", KEY_EQUAL}, {"comma", KEY_COMMA}, {"period", KEY_DOT},
        {"slash", KEY_SLASH}, {"backslash", KEY_BACKSLASH}, {"semicolon", KEY_SEMICOLON},
        {"quote", KEY_APOSTROPHE}, {"leftbracket", KEY_LEFTBRACE}, {"rightbracket", KEY_RIGHTBRACE},
        {"grave", KEY_GRAVE}, {"printscreen", KEY_SYSRQ}, {"scrolllock", KEY_SCROLLLOCK},
        {"pause", KEY_PAUSE}, {"menu", KEY_COMPOSE},
    };
    for (const auto& [name, code] : kKeys)
        if (key == name) return code;
    return 0;
}

int evdev_code_for_mouse(int button) {
    switch (button) {
        case 1: return BTN_LEFT;
        case 2: return BTN_RIGHT;
        case 3: return BTN_MIDDLE;
        case 4: return BTN_SIDE;
        case 5: return BTN_EXTRA;
        default: return 0;
    }
}

// ---------------------------------------------------------------------------------------------------- uinput helper

namespace {

const char* const kVirtualDeviceName = "VoiceController virtual input";
constexpr auto kCaptureTimeout = std::chrono::seconds(15);
constexpr auto kReplayGap = std::chrono::milliseconds(8);

int open_uinput(std::string* error) {
    int fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) fd = ::open("/dev/input/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        if (error) *error = "cannot open /dev/uinput (permission denied or module not loaded)";
        return -1;
    }
    return fd;
}

bool setup_uinput(int fd, bool passthrough) {
    if (ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0) return false;
    for (int k = 0; k <= KEY_MAX && k < 0x300; ++k) {
        if (k == KEY_RESERVED) continue;
        ioctl(fd, UI_SET_KEYBIT, k);
    }
    if (passthrough) {
        ioctl(fd, UI_SET_EVBIT, EV_REL);
        for (int r = 0; r <= REL_MAX; ++r) ioctl(fd, UI_SET_RELBIT, r);
        ioctl(fd, UI_SET_EVBIT, EV_ABS);
        for (int a = 0; a <= ABS_MAX; ++a) ioctl(fd, UI_SET_ABSBIT, a);
        ioctl(fd, UI_SET_EVBIT, EV_MSC);
        ioctl(fd, UI_SET_EVBIT, EV_LED);
        for (int l = 0; l <= LED_MAX; ++l) ioctl(fd, UI_SET_LEDBIT, l);
    }
    ioctl(fd, UI_SET_EVBIT, EV_SYN);
    struct uinput_setup usetup;
    std::memset(&usetup, 0, sizeof(usetup));
    usetup.id.bustype = BUS_USB;
    usetup.id.vendor = 0x5678;
    usetup.id.product = 0x0001;
    usetup.id.version = 1;
    std::strncpy(usetup.name, kVirtualDeviceName, UINPUT_MAX_NAME_SIZE - 1);
    if (ioctl(fd, UI_DEV_SETUP, &usetup) < 0) return false;
    if (ioctl(fd, UI_DEV_CREATE) < 0) return false;
    return true;
}

void write_input_event(int fd, int type, int code, int value) {
    if (fd < 0) return;
    struct input_event ev;
    std::memset(&ev, 0, sizeof(ev));
    ev.type = static_cast<__u16>(type);
    ev.code = static_cast<__u16>(code);
    ev.value = value;
    ssize_t n = ::write(fd, &ev, sizeof(ev));
    (void)n;
}

class UinputDevice {
public:
    ~UinputDevice() { close(); }
    bool open(bool passthrough, std::string* error = nullptr) {
        close();
        fd_ = open_uinput(error);
        if (fd_ < 0) return false;
        if (!setup_uinput(fd_, passthrough)) {
            if (error) *error = "failed to configure uinput device";
            close_raw();
            return false;
        }
        passthrough_ = passthrough;
        return true;
    }
    void close() {
        if (fd_ >= 0) {
            ioctl(fd_, UI_DEV_DESTROY);
            close_raw();
        }
    }
    bool is_open() const { return fd_ >= 0; }
    void emit(int type, int code, int value) {
        write_input_event(fd_, type, code, value);
        if (type != EV_SYN) write_input_event(fd_, EV_SYN, SYN_REPORT, 0);
    }
    void raw(int type, int code, int value) { write_input_event(fd_, type, code, value); }

private:
    void close_raw() {
        ::close(fd_);
        fd_ = -1;
        passthrough_ = false;
    }
    int fd_ = -1;
    bool passthrough_ = false;
};

struct Device {
    int fd = -1;
    std::string path;
    bool grabbed = false;
};

}  // namespace

// ---------------------------------------------------------------------------------------------------- evdev listener

class EvdevHotkeyListener : public HotkeyListener {
public:
    ~EvdevHotkeyListener() override { stop(); }

    bool start(Callback cb, std::string* error) override {
        if (started_) return true;
        cb_ = std::move(cb);
        if (pipe2(wake_pipe_, O_NONBLOCK | O_CLOEXEC) < 0) {
            if (error) *error = "pipe2 failed";
            cb_ = nullptr;
            return false;
        }
        epoll_fd_ = epoll_create1(EPOLL_CLOEXEC);
        if (epoll_fd_ < 0) {
            if (error) *error = "epoll_create1 failed";
            ::close(wake_pipe_[0]);
            ::close(wake_pipe_[1]);
            wake_pipe_[0] = wake_pipe_[1] = -1;
            cb_ = nullptr;
            return false;
        }
        running_.store(true);
        worker_ = std::thread([this] { run(); });
        started_ = true;
        return true;
    }

    void stop() override {
        if (!started_) return;
        running_.store(false);
        wake();
        if (worker_.joinable()) worker_.join();
        close_all_devices();
        if (inotify_fd_ >= 0) ::close(inotify_fd_);
        inotify_fd_ = -1;
        if (epoll_fd_ >= 0) ::close(epoll_fd_);
        epoll_fd_ = -1;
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
        std::string out;
        if (saw_eacces_) {
            out =
                "VoiceController cannot read /dev/input/event* (permission denied). Add your user to the input group: "
                "sudo usermod -aG input $USER, then log out and back in. Or install the udev rule "
                "packaging/linux/99-voicecontroller.rules into /etc/udev/rules.d/ (copy it, then run: sudo udevadm "
                "control --reload-rules && sudo udevadm trigger --subsystem-match=input), then restart VoiceController.";
        } else if (open_devices_ == 0) {
            out = "No keyboard or mouse input devices (/dev/input/event*) are accessible.";
        }
        if (!suppress_note_.empty()) {
            if (!out.empty()) out += " ";
            out += suppress_note_;
        }
        return out;
    }

private:
    using Command = std::function<void()>;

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

    bool any_suppress() const {
        for (const auto& b : bindings_)
            if (b.suppress) return true;
        return false;
    }

    void apply_bindings(const std::vector<Binding>& bindings) {
        bindings_ = bindings;
        matcher_.set_bindings(bindings);
        const bool want_suppress = any_suppress();
        const char* opt = std::getenv("VC_EVDEV_SUPPRESS");
        const bool opt_in = opt && std::string(opt) == "1";
        std::string note;
        if (want_suppress && opt_in && !passthrough_.is_open()) {
            std::string err;
            if (!passthrough_.open(true, &err)) note = "Suppression on evdev needs a writable /dev/uinput: " + err + ".";
        }
        if (want_suppress && !passthrough_.is_open() && note.empty()) {
            if (opt_in)
                note = "Suppression on evdev needs a writable /dev/uinput (VC_EVDEV_SUPPRESS=1 is set).";
            else
                note =
                    "Key suppression is unavailable on the evdev backend (Wayland): hotkeys are detected but the "
                    "foreground app also receives the key. Set VC_EVDEV_SUPPRESS=1 (needs /dev/uinput access) to enable "
                    "passthrough suppression.";
        }
        if (!want_suppress && passthrough_.is_open()) passthrough_.close();
        // (Un)grab devices while suppression is active, so events can be forwarded through uinput minus hotkeys.
        for (auto& [fd, dev] : devices_) {
            if (want_suppress && passthrough_.is_open() && !dev.grabbed) {
                if (ioctl(dev.fd, EVIOCGRAB, 1) == 0) dev.grabbed = true;
            } else if ((!want_suppress || !passthrough_.is_open()) && dev.grabbed) {
                ioctl(dev.fd, EVIOCGRAB, 0);
                dev.grabbed = false;
            }
        }
        std::lock_guard<std::mutex> l(mu_);
        suppress_note_ = note;
    }

    void start_capture(std::function<void(const Binding&)> cb) {
        capture_cb_ = std::move(cb);
        capture_active_ = true;
        capture_.reset();
        capture_deadline_ = std::chrono::steady_clock::now() + kCaptureTimeout;
    }

    void finish_capture(bool cancel, const Binding& result) {
        if (!capture_active_) return;
        capture_active_ = false;
        auto cb = std::move(capture_cb_);
        capture_cb_ = nullptr;
        if (cb) cb(cancel ? Binding() : result);
    }

    void do_replay(const Binding& b) {
        if (b.kind == Binding::Kind::None) return;
        int code = b.kind == Binding::Kind::Mouse ? evdev_code_for_mouse(b.mouse_button)
                                                  : evdev_code_for_canonical(b.key);
        if (code == 0) return;
        UinputDevice inj;
        if (!inj.open(false)) return;
        std::vector<int> mod_codes;
        if (b.kind == Binding::Kind::Key) {
            if (b.modifiers & kModCtrl) mod_codes.push_back(KEY_LEFTCTRL);
            if (b.modifiers & kModShift) mod_codes.push_back(KEY_LEFTSHIFT);
            if (b.modifiers & kModAlt) mod_codes.push_back(KEY_LEFTALT);
            if (b.modifiers & kModMeta) mod_codes.push_back(KEY_LEFTMETA);
        }
        for (int m : mod_codes) inj.emit(EV_KEY, m, 1);
        inj.emit(EV_KEY, code, 1);
        std::this_thread::sleep_for(kReplayGap);
        inj.emit(EV_KEY, code, 0);
        for (auto it = mod_codes.rbegin(); it != mod_codes.rend(); ++it) inj.emit(EV_KEY, *it, 0);
    }

    void run() {
        inotify_fd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (inotify_fd_ >= 0) {
            inotify_add_watch(inotify_fd_, "/dev/input",
                              IN_CREATE | IN_ATTRIB | IN_MOVED_TO | IN_DELETE | IN_DELETE_SELF);
            add_epoll(inotify_fd_);
        }
        add_epoll(wake_pipe_[0]);
        scan_devices();

        epoll_event events[32];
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
            int n = epoll_wait(epoll_fd_, events, 32, timeout_ms);
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            for (int i = 0; i < n; ++i) {
                int fd = events[i].data.fd;
                if (fd == wake_pipe_[0]) {
                    char buf[64];
                    while (::read(wake_pipe_[0], buf, sizeof(buf)) > 0) {}
                    drain_commands();
                } else if (fd == inotify_fd_) {
                    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
                    while (::read(inotify_fd_, buf, sizeof(buf)) > 0) {}
                    scan_devices();
                } else {
                    handle_device_event(fd, events[i].events);
                }
            }
        }
        close_all_devices();
        if (passthrough_.is_open()) passthrough_.close();
    }

    void drain_commands() {
        std::deque<Command> local;
        {
            std::lock_guard<std::mutex> l(mu_);
            local.swap(commands_);
        }
        for (auto& c : local) c();
    }

    void add_epoll(int fd) {
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.fd = fd;
        epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, fd, &ev);
    }

    bool device_open(const std::string& path) const {
        for (const auto& [fd, dev] : devices_)
            if (dev.path == path) return true;
        return false;
    }

    void scan_devices() {
        DIR* d = opendir("/dev/input");
        if (!d) {
            if (errno == EACCES || errno == EPERM) {
                std::lock_guard<std::mutex> l(mu_);
                saw_eacces_ = true;
            }
            return;
        }
        while (dirent* ent = readdir(d)) {
            if (std::strncmp(ent->d_name, "event", 5) != 0) continue;
            std::string path = std::string("/dev/input/") + ent->d_name;
            if (device_open(path)) continue;
            int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) {
                if (errno == EACCES || errno == EPERM) {
                    std::lock_guard<std::mutex> l(mu_);
                    saw_eacces_ = true;
                }
                continue;
            }
            char name[80] = {};
            if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0 && std::strcmp(name, kVirtualDeviceName) == 0) {
                ::close(fd);
                continue;
            }
            unsigned long evbits[((EV_MAX / (8 * sizeof(unsigned long))) + 1)] = {};
            const size_t ev_word = EV_KEY / (8 * sizeof(unsigned long));
            if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits) < 0 ||
                !(evbits[ev_word] & (1UL << (EV_KEY % (8 * sizeof(unsigned long)))))) {
                ::close(fd);
                continue;
            }
            Device dev;
            dev.fd = fd;
            dev.path = path;
            if (any_suppress() && passthrough_.is_open() && ioctl(fd, EVIOCGRAB, 1) == 0) dev.grabbed = true;
            add_epoll(fd);
            devices_[fd] = dev;
        }
        closedir(d);
        std::lock_guard<std::mutex> l(mu_);
        open_devices_ = static_cast<int>(devices_.size());
    }

    void close_device(int fd) {
        auto it = devices_.find(fd);
        if (it == devices_.end()) return;
        if (it->second.grabbed) ioctl(fd, EVIOCGRAB, 0);
        epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
        ::close(fd);
        devices_.erase(it);
        std::lock_guard<std::mutex> l(mu_);
        open_devices_ = static_cast<int>(devices_.size());
    }

    void close_all_devices() {
        std::vector<int> fds;
        for (const auto& [fd, dev] : devices_) fds.push_back(fd);
        for (int fd : fds) close_device(fd);
    }

    void handle_device_event(int fd, uint32_t evmask) {
        if (evmask & (EPOLLHUP | EPOLLERR)) {
            close_device(fd);
            return;
        }
        auto it = devices_.find(fd);
        if (it == devices_.end()) return;
        const bool forward = passthrough_.is_open() && it->second.grabbed;
        for (;;) {
            struct input_event evs[32];
            ssize_t n = ::read(fd, evs, sizeof(evs));
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
                if (n == 0) break;
                close_device(fd);
                return;
            }
            size_t count = static_cast<size_t>(n) / sizeof(evs[0]);
            for (size_t i = 0; i < count; ++i) {
                const struct input_event& e = evs[i];
                if (e.type == EV_SYN) {
                    if (forward) passthrough_.raw(EV_SYN, e.code, e.value);
                    continue;
                }
                bool swallow = false;
                if (e.type == EV_KEY) {
                    EvdevMapping m = evdev_map_code(e.code);
                    if (m.valid) {
                        InputEvent ie;
                        ie.mouse = m.mouse;
                        ie.mouse_button = m.mouse_button;
                        ie.key = m.key;
                        ie.down = e.value != 0;
                        // e.value 2 (autorepeat) is mapped to a repeated down; the matcher never re-fires a repeat.
                        MatchAction act = matcher_.on_event(ie);
                        if (capture_active_ && e.value == 1) {
                            Binding result;
                            if (capture_.on_event(ie, &result)) finish_capture(false, result);
                        } else if (!capture_active_ && act.emit && cb_) {
                            cb_(act.down, act.binding);
                        }
                        swallow = act.suppress;
                    }
                }
                if (forward && !swallow) {
                    passthrough_.raw(e.type, e.code, e.value);
                    if (e.type != EV_SYN) passthrough_.raw(EV_SYN, SYN_REPORT, 0);
                }
            }
        }
    }

    Callback cb_;
    BindingMatcher matcher_;
    CaptureSession capture_;
    std::vector<Binding> bindings_;
    UinputDevice passthrough_;
    std::map<int, Device> devices_;
    std::thread worker_;
    std::atomic<bool> running_{false};
    bool started_ = false;
    int epoll_fd_ = -1;
    int inotify_fd_ = -1;
    int wake_pipe_[2] = {-1, -1};
    mutable std::mutex mu_;
    std::deque<Command> commands_;
    bool saw_eacces_ = false;
    int open_devices_ = 0;
    std::string suppress_note_;

    std::function<void(const Binding&)> capture_cb_;
    bool capture_active_ = false;
    std::chrono::steady_clock::time_point capture_deadline_;
};

std::unique_ptr<HotkeyListener> make_evdev_listener() { return std::make_unique<EvdevHotkeyListener>(); }

bool evdev_backend_available() { return true; }

}  // namespace linux_detail
}  // namespace vc::platform

#else  // !__linux__

namespace vc::platform {
namespace linux_detail {

std::unique_ptr<HotkeyListener> make_evdev_listener() { return nullptr; }
bool evdev_backend_available() { return false; }

}  // namespace linux_detail
}  // namespace vc::platform

#endif
