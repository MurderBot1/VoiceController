// Temporary Windows adapter: exposes the existing mouse_hook (XButton1/XButton2 + replay) through the portable
// platform::HotkeyListener interface so Assistant owns push-to-talk on every OS. A02 replaces this with the real
// low-level keyboard/mouse listener (win_hotkey.cpp) and takes over make_hotkey_listener().
#include <windows.h>

#include <memory>
#include <string>
#include <utility>

#include "input/mouse_hook.h"
#include "platform/hotkey.h"

namespace vc::platform {
namespace {

constexpr UINT kHotkeyMessage = WM_APP + 10;

class MouseHotkeyListener : public HotkeyListener {
public:
    ~MouseHotkeyListener() override { stop(); }

    bool start(Callback cb, std::string* error) override {
        if (started_) return true;
        cb_ = std::move(cb);
        if (!ensure_class()) {
            if (error) *error = "could not register hotkey window class";
            cb_ = nullptr;
            return false;
        }
        hwnd_ = CreateWindowExW(0, kClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), this);
        if (!hwnd_) {
            if (error) *error = "could not create hotkey message window";
            cb_ = nullptr;
            return false;
        }
        if (!mouse_hook::start(hwnd_, kHotkeyMessage)) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
            cb_ = nullptr;
            if (error) *error = "mouse hook failed to install";
            return false;
        }
        started_ = true;
        return true;
    }

    void stop() override {
        if (!started_) return;
        mouse_hook::stop();
        if (hwnd_) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
        cb_ = nullptr;
        started_ = false;
    }

    void set_bindings(const std::vector<Binding>& bindings) override {
        int mask = 0;
        bool suppress = false;
        for (const auto& b : bindings) {
            if (b.kind != Binding::Kind::Mouse) continue;  // keyboard bindings need A02's listener
            int bit = 0;
            if (b.mouse_button == 4) bit = 1;       // x1 (Back) = XButton1
            else if (b.mouse_button == 5) bit = 2;  // x2 (Forward) = XButton2
            if (!bit) continue;
            mask |= bit;
            if (b.suppress) suppress = true;
        }
        mask_ = mask;
        suppress_ = suppress;
        const char* which = mask == 3 ? "both" : (mask == 2 ? "xbutton2" : "xbutton1");
        mouse_hook::configure(which, suppress_ && mask_ != 0);
    }

    void capture(std::function<void(const Binding&)> cb) override {
        // Capture needs the full keyboard/mouse hook (A02); until then report a cancelled capture.
        if (cb) {
            Binding none;
            cb(none);
        }
    }
    void cancel_capture() override {}

    void replay(const Binding& b) override {
        if (b.kind != Binding::Kind::Mouse) return;
        if (b.mouse_button == 4) mouse_hook::replay_click(1);
        else if (b.mouse_button == 5) mouse_hook::replay_click(2);
    }

private:
    static bool ensure_class() {
        static bool ok = [] {
            WNDCLASSEXW wc{sizeof(wc)};
            wc.lpfnWndProc = wnd_proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = kClassName;
            if (RegisterClassExW(&wc)) return true;
            return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        }();
        return ok;
    }

    static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) {
            auto* self = reinterpret_cast<MouseHotkeyListener*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        auto* self = reinterpret_cast<MouseHotkeyListener*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (self && m == kHotkeyMessage) {
            int bit = l == 2 ? 2 : 1;
            if (self->mask_ & bit) {
                Binding b;
                b.kind = Binding::Kind::Mouse;
                b.mouse_button = bit == 2 ? 5 : 4;
                b.suppress = self->suppress_;
                if (self->cb_) self->cb_(w == 1, b);
            }
            return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }

    static constexpr wchar_t kClassName[] = L"VCMouseHotkeyListener";

    HWND hwnd_ = nullptr;
    Callback cb_;
    bool started_ = false;
    int mask_ = 1;
    bool suppress_ = true;
};

}  // namespace

std::unique_ptr<HotkeyListener> make_hotkey_listener() { return std::make_unique<MouseHotkeyListener>(); }

}  // namespace vc::platform
