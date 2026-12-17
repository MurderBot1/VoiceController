// Windows implementation of platform::HotkeyListener, replacing the old mouse-only hook (src/input/mouse_hook.*).
// Both WH_KEYBOARD_LL and WH_MOUSE_LL are installed on a dedicated message-pump thread. The hook callbacks only:
//   - drop replayed input (dwExtraInfo == kReplayMarker),
//   - map the OS event to a canonical InputEvent,
//   - feed the portable BindingMatcher under a mutex and queue the outcome,
//   - swallow the event when told to, or pass it on with CallNextHookEx.
// Callbacks to the app are invoked later on the pump thread (or the caller's thread for capture cancel), never while
// holding the lock and never inside the hook callback itself.
#include "input/win_hotkey.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <deque>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "platform/binding_matcher.h"
#include "platform/hotkey.h"
#include "util.h"

namespace vc::platform {
namespace {

constexpr UINT_PTR kRehookTimer = 1;
constexpr UINT_PTR kCaptureTimer = 2;
constexpr UINT kRehookIntervalMs = 60 * 1000;
constexpr UINT kCaptureTimeoutMs = 15 * 1000;
constexpr UINT kMsgProcess = WM_APP + 20;
constexpr UINT kMsgCaptureTimerReset = WM_APP + 21;

// ---- canonical key names <-> Windows virtual keys / scan codes -------------------------------------------------

struct ScanName {
    BYTE scan;
    const char* name;
};

// Printable main-block keys, indexed by set-1 scan code. Using scan codes keeps the binding physical regardless of
// the active keyboard layout (AZERTY, QWERTZ...) and IME state.
constexpr ScanName kScanNames[] = {
    {0x02, "1"},          {0x03, "2"},           {0x04, "3"},           {0x05, "4"},          {0x06, "5"},
    {0x07, "6"},          {0x08, "7"},           {0x09, "8"},           {0x0A, "9"},          {0x0B, "0"},
    {0x0C, "minus"},      {0x0D, "equals"},
    {0x10, "q"},          {0x11, "w"},           {0x12, "e"},           {0x13, "r"},          {0x14, "t"},
    {0x15, "y"},          {0x16, "u"},           {0x17, "i"},           {0x18, "o"},          {0x19, "p"},
    {0x1A, "leftbracket"},{0x1B, "rightbracket"},
    {0x1E, "a"},          {0x1F, "s"},           {0x20, "d"},           {0x21, "f"},          {0x22, "g"},
    {0x23, "h"},          {0x24, "j"},           {0x25, "k"},           {0x26, "l"},          {0x27, "semicolon"},
    {0x28, "quote"},      {0x29, "grave"},       {0x2B, "backslash"},
    {0x2C, "z"},          {0x2D, "x"},           {0x2E, "c"},           {0x2F, "v"},          {0x30, "b"},
    {0x31, "n"},          {0x32, "m"},           {0x33, "comma"},       {0x34, "period"},     {0x35, "slash"},
    {0x39, "space"},
};

const char* scan_key_name(BYTE scan) {
    for (const auto& s : kScanNames)
        if (s.scan == scan) return s.name;
    return nullptr;
}

// Non-printable named keys identified by virtual-key code (modifier side is resolved with scan/extended).
const char* named_key_name(DWORD vk, DWORD scan, bool extended) {
    if (vk == VK_CONTROL) return extended ? "rightctrl" : "leftctrl";
    if (vk == VK_SHIFT) return scan == 0x36 ? "rightshift" : "leftshift";
    if (vk == VK_MENU) return extended ? "rightalt" : "leftalt";
    if (vk == VK_LWIN) return (scan == 0x5C || extended) ? "rightmeta" : "leftmeta";
    if (vk == VK_RWIN) return "rightmeta";

    if (vk >= VK_F1 && vk <= VK_F24) {
        static const char* const kF[] = {"f1",  "f2",  "f3",  "f4",  "f5",  "f6",  "f7",  "f8",
                                         "f9",  "f10", "f11", "f12", "f13", "f14", "f15", "f16",
                                         "f17", "f18", "f19", "f20", "f21", "f22", "f23", "f24"};
        return kF[vk - VK_F1];
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        static const char* const kNum[] = {"numpad0", "numpad1", "numpad2", "numpad3", "numpad4",
                                           "numpad5", "numpad6", "numpad7", "numpad8", "numpad9"};
        return kNum[vk - VK_NUMPAD0];
    }
    switch (vk) {
        case VK_RETURN: return extended ? "numpadenter" : "enter";
        case VK_TAB: return "tab";
        case VK_ESCAPE: return "escape";
        case VK_BACK: return "backspace";
        case VK_CAPITAL: return "capslock";
        case VK_LEFT: return "left";
        case VK_RIGHT: return "right";
        case VK_UP: return "up";
        case VK_DOWN: return "down";
        case VK_HOME: return "home";
        case VK_END: return "end";
        case VK_PRIOR: return "pageup";
        case VK_NEXT: return "pagedown";
        case VK_INSERT: return "insert";
        case VK_DELETE: return "delete";
        case VK_LCONTROL: return "leftctrl";
        case VK_RCONTROL: return "rightctrl";
        case VK_LSHIFT: return "leftshift";
        case VK_RSHIFT: return "rightshift";
        case VK_LMENU: return "leftalt";
        case VK_RMENU: return "rightalt";
        case VK_ADD: return "numpadadd";
        case VK_SUBTRACT: return "numpadsubtract";
        case VK_MULTIPLY: return "numpadmultiply";
        case VK_DIVIDE: return "numpaddivide";
        case VK_DECIMAL: return "numpaddecimal";
        case VK_SNAPSHOT: return "printscreen";
        case VK_SCROLL: return "scrolllock";
        case VK_PAUSE: return "pause";
        case VK_APPS: return "menu";
        default: return nullptr;
    }
}

const char* vk_punctuation_name(DWORD vk) {
    switch (vk) {
        case VK_OEM_MINUS: return "minus";
        case VK_OEM_PLUS: return "equals";
        case VK_OEM_COMMA: return "comma";
        case VK_OEM_PERIOD: return "period";
        case VK_OEM_2: return "slash";
        case VK_OEM_5: return "backslash";
        case VK_OEM_1: return "semicolon";
        case VK_OEM_7: return "quote";
        case VK_OEM_4: return "leftbracket";
        case VK_OEM_6: return "rightbracket";
        case VK_OEM_3: return "grave";
        default: return nullptr;
    }
}

std::string canonical_key(DWORD vk, DWORD scan, bool extended) {
    if (const char* n = named_key_name(vk, scan, extended)) return n;
    if (const char* n = scan_key_name(static_cast<BYTE>(scan & 0xFF))) return n;
    if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(std::tolower(static_cast<int>(vk))));
    if (vk >= '0' && vk <= '9') return std::string(1, static_cast<char>(vk));
    if (const char* n = vk_punctuation_name(vk)) return n;
    return {};
}

WORD vk_from_name(const std::string& name) {
    if (name.size() == 1) {
        char c = name[0];
        if (c >= 'a' && c <= 'z') return static_cast<WORD>('A' + (c - 'a'));
        if (c >= '0' && c <= '9') return static_cast<WORD>(c);
        return 0;
    }
    if (name.size() >= 2 && name.size() <= 3 && name[0] == 'f') {
        int n = 0;
        for (size_t i = 1; i < name.size(); ++i) {
            if (name[i] < '0' || name[i] > '9') return 0;
            n = n * 10 + (name[i] - '0');
        }
        if (n >= 1 && n <= 24) return static_cast<WORD>(VK_F1 + n - 1);
        return 0;
    }
    if (name.size() == 7 && name.compare(0, 6, "numpad") == 0 && name[6] >= '0' && name[6] <= '9')
        return static_cast<WORD>(VK_NUMPAD0 + (name[6] - '0'));

    if (name == "space") return VK_SPACE;
    if (name == "enter") return VK_RETURN;
    if (name == "tab") return VK_TAB;
    if (name == "escape") return VK_ESCAPE;
    if (name == "backspace") return VK_BACK;
    if (name == "capslock") return VK_CAPITAL;
    if (name == "left") return VK_LEFT;
    if (name == "right") return VK_RIGHT;
    if (name == "up") return VK_UP;
    if (name == "down") return VK_DOWN;
    if (name == "home") return VK_HOME;
    if (name == "end") return VK_END;
    if (name == "pageup") return VK_PRIOR;
    if (name == "pagedown") return VK_NEXT;
    if (name == "insert") return VK_INSERT;
    if (name == "delete") return VK_DELETE;
    if (name == "leftctrl") return VK_LCONTROL;
    if (name == "rightctrl") return VK_RCONTROL;
    if (name == "leftshift") return VK_LSHIFT;
    if (name == "rightshift") return VK_RSHIFT;
    if (name == "leftalt") return VK_LMENU;
    if (name == "rightalt") return VK_RMENU;
    if (name == "leftmeta") return VK_LWIN;
    if (name == "rightmeta") return VK_RWIN;
    if (name == "numpadadd") return VK_ADD;
    if (name == "numpadsubtract") return VK_SUBTRACT;
    if (name == "numpadmultiply") return VK_MULTIPLY;
    if (name == "numpaddivide") return VK_DIVIDE;
    if (name == "numpaddecimal") return VK_DECIMAL;
    if (name == "numpadenter") return VK_RETURN;
    if (name == "minus") return VK_OEM_MINUS;
    if (name == "equals") return VK_OEM_PLUS;
    if (name == "comma") return VK_OEM_COMMA;
    if (name == "period") return VK_OEM_PERIOD;
    if (name == "slash") return VK_OEM_2;
    if (name == "backslash") return VK_OEM_5;
    if (name == "semicolon") return VK_OEM_1;
    if (name == "quote") return VK_OEM_7;
    if (name == "leftbracket") return VK_OEM_4;
    if (name == "rightbracket") return VK_OEM_6;
    if (name == "grave") return VK_OEM_3;
    if (name == "printscreen") return VK_SNAPSHOT;
    if (name == "scrolllock") return VK_SCROLL;
    if (name == "pause") return VK_PAUSE;
    if (name == "menu") return VK_APPS;
    return 0;
}

bool is_extended_name(const std::string& name) {
    return name == "rightctrl" || name == "rightalt" || name == "rightmeta" || name == "left" || name == "right" ||
           name == "up" || name == "down" || name == "home" || name == "end" || name == "pageup" ||
           name == "pagedown" || name == "insert" || name == "delete" || name == "numpadenter" ||
           name == "numpaddivide" || name == "printscreen";
}

INPUT key_input(WORD vk, bool down, bool extended, ULONG_PTR marker) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = (down ? 0 : KEYEVENTF_KEYUP) | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
    in.ki.dwExtraInfo = marker;
    return in;
}

// ---- listener --------------------------------------------------------------------------------------------------

class WinHotkeyListener : public HotkeyListener {
public:
    ~WinHotkeyListener() override { stop(); }

    bool start(Callback cb, std::string* error) override {
        std::lock_guard<std::mutex> life(life_mu_);
        if (started_.load()) return true;
        {
            std::lock_guard<std::mutex> lk(mu_);
            cb_ = std::move(cb);
            pending_.clear();
            matcher_.reset_state();
        }
        std::promise<bool> ready;
        auto fut = ready.get_future();
        try {
            thread_ = std::thread([this, &ready] { thread_main(&ready); });
        } catch (...) {
            if (error) *error = "could not start hotkey thread";
            std::lock_guard<std::mutex> lk(mu_);
            cb_ = nullptr;
            return false;
        }
        const bool ok = fut.get();
        if (!ok) {
            if (thread_.joinable()) thread_.join();
            {
                std::lock_guard<std::mutex> lk(mu_);
                cb_ = nullptr;
                capture_cb_ = nullptr;
                pending_.clear();
                matcher_.reset_state();
            }
            if (error) *error = "could not install low-level keyboard/mouse hooks";
            return false;
        }
        started_.store(true);
        return true;
    }

    void stop() override {
        std::lock_guard<std::mutex> life(life_mu_);
        if (thread_.joinable()) {
            if (DWORD tid = pump_tid_.load()) PostThreadMessageW(tid, WM_QUIT, 0, 0);
            thread_.join();
        }
        started_.store(false);
        std::function<void(const Binding&)> cancelled;
        {
            std::lock_guard<std::mutex> lk(mu_);
            cb_ = nullptr;
            cancelled = std::move(capture_cb_);
            capture_cb_ = nullptr;
            pending_.clear();
            matcher_.reset_state();
        }
        if (cancelled) cancelled(Binding{});
    }

    void set_bindings(const std::vector<Binding>& bindings) override {
        std::lock_guard<std::mutex> lk(mu_);
        matcher_.set_bindings(bindings);
    }

    void capture(std::function<void(const Binding&)> cb) override {
        std::function<void(const Binding&)> replaced;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (matcher_.capturing()) replaced = std::move(capture_cb_);
            capture_cb_ = std::move(cb);
            matcher_.begin_capture();
        }
        if (replaced) replaced(Binding{});
        if (!started_.load()) {
            std::function<void(const Binding&)> cancelled;
            {
                std::lock_guard<std::mutex> lk(mu_);
                matcher_.cancel_capture();
                cancelled = std::move(capture_cb_);
                capture_cb_ = nullptr;
            }
            if (cancelled) cancelled(Binding{});
            return;
        }
        if (DWORD tid = pump_tid_.load()) PostThreadMessageW(tid, kMsgCaptureTimerReset, 0, 0);
    }

    void cancel_capture() override {
        std::function<void(const Binding&)> cancelled;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (matcher_.cancel_capture()) {
                cancelled = std::move(capture_cb_);
                capture_cb_ = nullptr;
            }
        }
        if (cancelled) cancelled(Binding{});
    }

    void replay(const Binding& b) override {
        if (b.kind == Binding::Kind::Mouse) {
            DWORD down_flag = 0, up_flag = 0, data = 0;
            switch (b.mouse_button) {
                case 1: down_flag = MOUSEEVENTF_LEFTDOWN; up_flag = MOUSEEVENTF_LEFTUP; break;
                case 2: down_flag = MOUSEEVENTF_RIGHTDOWN; up_flag = MOUSEEVENTF_RIGHTUP; break;
                case 3: down_flag = MOUSEEVENTF_MIDDLEDOWN; up_flag = MOUSEEVENTF_MIDDLEUP; break;
                case 4: down_flag = MOUSEEVENTF_XDOWN; up_flag = MOUSEEVENTF_XUP; data = XBUTTON1; break;
                case 5: down_flag = MOUSEEVENTF_XDOWN; up_flag = MOUSEEVENTF_XUP; data = XBUTTON2; break;
                default: return;
            }
            INPUT in[2] = {};
            for (int i = 0; i < 2; ++i) {
                in[i].type = INPUT_MOUSE;
                in[i].mi.dwFlags = i == 0 ? down_flag : up_flag;
                in[i].mi.mouseData = data;
                in[i].mi.dwExtraInfo = win_hotkey::kReplayMarker;
            }
            SendInput(2, in, sizeof(INPUT));
            return;
        }
        if (b.kind != Binding::Kind::Key) return;
        const WORD vk = vk_from_name(b.key);
        if (!vk) return;
        const bool extended = is_extended_name(b.key);
        std::vector<INPUT> in;
        // Re-press the modifiers held at trigger time so a suppressed chord (e.g. Ctrl+Shift+Space) passes through.
        struct ModKey { unsigned bit; WORD vk; };
        const ModKey mods[] = {{kModCtrl, VK_LCONTROL}, {kModShift, VK_LSHIFT}, {kModAlt, VK_LMENU}, {kModMeta, VK_LWIN}};
        for (const auto& m : mods)
            if (b.modifiers & m.bit) in.push_back(key_input(m.vk, true, false, win_hotkey::kReplayMarker));
        in.push_back(key_input(vk, true, extended, win_hotkey::kReplayMarker));
        in.push_back(key_input(vk, false, extended, win_hotkey::kReplayMarker));
        for (auto it = std::rbegin(mods); it != std::rend(mods); ++it)
            if (b.modifiers & it->bit) in.push_back(key_input(it->vk, false, false, win_hotkey::kReplayMarker));
        SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
    }

private:
    struct Pending {
        enum class Kind { Down, Up, Capture } kind = Kind::Down;
        Binding binding;
        std::function<void(const Binding&)> capture_cb;
    };

    static LRESULT CALLBACK keyboard_proc(int code, WPARAM wp, LPARAM lp) {
        auto* self = tl_self;
        if (code == HC_ACTION && self &&
            (wp == WM_KEYDOWN || wp == WM_KEYUP || wp == WM_SYSKEYDOWN || wp == WM_SYSKEYUP)) {
            auto* k = reinterpret_cast<KBDLLHOOKSTRUCT*>(lp);
            if (!win_hotkey::is_replay_marked(k->dwExtraInfo)) {
                InputEvent e;
                e.kind = Binding::Kind::Key;
                e.key = canonical_key(k->vkCode, k->scanCode, (k->flags & LLKHF_EXTENDED) != 0);
                e.down = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
                if (self->process_event(e)) return 1;
            }
        }
        return CallNextHookEx(nullptr, code, wp, lp);
    }

    static LRESULT CALLBACK mouse_proc(int code, WPARAM wp, LPARAM lp) {
        auto* self = tl_self;
        if (code == HC_ACTION && self) {
            auto* m = reinterpret_cast<MSLLHOOKSTRUCT*>(lp);
            if (!win_hotkey::is_replay_marked(m->dwExtraInfo)) {
                InputEvent e;
                e.kind = Binding::Kind::Mouse;
                switch (wp) {
                    case WM_LBUTTONDOWN: e.mouse_button = 1; e.down = true; break;
                    case WM_LBUTTONUP: e.mouse_button = 1; e.down = false; break;
                    case WM_RBUTTONDOWN: e.mouse_button = 2; e.down = true; break;
                    case WM_RBUTTONUP: e.mouse_button = 2; e.down = false; break;
                    case WM_MBUTTONDOWN: e.mouse_button = 3; e.down = true; break;
                    case WM_MBUTTONUP: e.mouse_button = 3; e.down = false; break;
                    case WM_XBUTTONDOWN: {
                        const WORD xb = HIWORD(m->mouseData);
                        e.mouse_button = xb == XBUTTON1 ? 4 : (xb == XBUTTON2 ? 5 : 0);
                        e.down = true;
                        break;
                    }
                    case WM_XBUTTONUP: {
                        const WORD xb = HIWORD(m->mouseData);
                        e.mouse_button = xb == XBUTTON1 ? 4 : (xb == XBUTTON2 ? 5 : 0);
                        e.down = false;
                        break;
                    }
                    default: break;
                }
                if (e.mouse_button && self->process_event(e)) return 1;
            }
        }
        return CallNextHookEx(nullptr, code, wp, lp);
    }

    // Called by the hook callbacks on the pump thread. Returns true when the OS event must be swallowed.
    bool process_event(const InputEvent& e) {
        if (e.kind == Binding::Kind::Key && e.key.empty()) return false;
        bool need_post = false;
        bool swallow = false;
        {
            std::lock_guard<std::mutex> lk(mu_);
            const MatchOutcome out = matcher_.on_event(e);
            swallow = out.swallow;
            if (out.fire) {
                Pending p;
                p.kind = out.down ? Pending::Kind::Down : Pending::Kind::Up;
                p.binding = out.binding;
                pending_.push_back(std::move(p));
                need_post = true;
            } else if (out.captured) {
                Pending p;
                p.kind = Pending::Kind::Capture;
                p.binding = out.binding;
                p.capture_cb = std::move(capture_cb_);
                capture_cb_ = nullptr;
                pending_.push_back(std::move(p));
                need_post = true;
            }
        }
        if (need_post) PostThreadMessageW(GetCurrentThreadId(), kMsgProcess, 0, 0);
        return swallow;
    }

    void drain_pending() {
        std::deque<Pending> items;
        Callback cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            items.swap(pending_);
            cb = cb_;
        }
        for (auto& p : items) {
            if (p.kind == Pending::Kind::Capture) {
                if (p.capture_cb) p.capture_cb(p.binding);
            } else if (cb) {
                cb(p.kind == Pending::Kind::Down, p.binding);
            }
        }
    }

    void on_capture_timeout() {
        std::function<void(const Binding&)> cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (matcher_.cancel_capture()) {
                cb = std::move(capture_cb_);
                capture_cb_ = nullptr;
            }
        }
        if (cb) cb(Binding{});
    }

    void install_hooks() {
        // Windows silently drops a low-level hook whose callback ever stalls; refresh both every minute.
        if (key_hook_) UnhookWindowsHookEx(key_hook_);
        if (mouse_hook_) UnhookWindowsHookEx(mouse_hook_);
        const HINSTANCE inst = GetModuleHandleW(nullptr);
        key_hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard_proc, inst, 0);
        mouse_hook_ = SetWindowsHookExW(WH_MOUSE_LL, mouse_proc, inst, 0);
        if (!key_hook_ || !mouse_hook_) log("win_hotkey: hook install failed (keyboard=%p mouse=%p, err=%lu)", key_hook_,
                                           mouse_hook_, GetLastError());
    }

    void uninstall_hooks() {
        if (key_hook_) UnhookWindowsHookEx(key_hook_);
        if (mouse_hook_) UnhookWindowsHookEx(mouse_hook_);
        key_hook_ = nullptr;
        mouse_hook_ = nullptr;
    }

    void thread_main(std::promise<bool>* ready) {
        tl_self = this;
        MSG msg;
        PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // create the thread message queue
        pump_tid_.store(GetCurrentThreadId());
        install_hooks();
        const bool ok = key_hook_ != nullptr && mouse_hook_ != nullptr;
        ready->set_value(ok);
        if (!ok) {
            uninstall_hooks();
            pump_tid_.store(0);
            tl_self = nullptr;
            return;
        }
        SetTimer(nullptr, kRehookTimer, kRehookIntervalMs, nullptr);
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_TIMER) {
                if (msg.wParam == kRehookTimer) {
                    install_hooks();
                } else if (msg.wParam == kCaptureTimer) {
                    KillTimer(nullptr, kCaptureTimer);
                    on_capture_timeout();
                }
            } else if (msg.message == kMsgProcess) {
                drain_pending();
            } else if (msg.message == kMsgCaptureTimerReset) {
                KillTimer(nullptr, kCaptureTimer);
                SetTimer(nullptr, kCaptureTimer, kCaptureTimeoutMs, nullptr);
            }
        }
        KillTimer(nullptr, kRehookTimer);
        KillTimer(nullptr, kCaptureTimer);
        uninstall_hooks();
        pump_tid_.store(0);
        tl_self = nullptr;
    }

    static thread_local WinHotkeyListener* tl_self;

    std::mutex life_mu_;  // serialises start/stop
    std::mutex mu_;       // protects cb_, capture_cb_, matcher_, pending_
    Callback cb_;
    std::function<void(const Binding&)> capture_cb_;
    BindingMatcher matcher_;
    std::deque<Pending> pending_;
    std::thread thread_;
    std::atomic<DWORD> pump_tid_{0};
    std::atomic<bool> started_{false};
    HHOOK key_hook_ = nullptr;    // pump thread only
    HHOOK mouse_hook_ = nullptr;  // pump thread only
};

thread_local WinHotkeyListener* WinHotkeyListener::tl_self = nullptr;

}  // namespace

std::unique_ptr<HotkeyListener> make_hotkey_listener() { return std::make_unique<WinHotkeyListener>(); }

}  // namespace vc::platform
