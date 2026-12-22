// "Watch what I do": start_watching / stop_watching. Privacy rules:
//  - input is observed only between an explicit start and stop (at most teach::kMaxSeconds), with an indicator on screen;
//  - characters are never read from the keyboard: typed text is what appeared in the focused field, and password fields
//    are never read at all;
//  - nothing is logged or sent to the model; the steps are shown locally and saved only if the user presses Save.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <future>
#include <mutex>
#include <thread>

#include "tools/app_logic.h"
#include "tools/builtin.h"
#include "tools/invoke.h"
#include "tools/teach_win.h"
#include "tools/uia_common.h"
#include "tools/win_util.h"
#include "util.h"

namespace vc::teach::win {
namespace {
using tools::json;
using namespace tools::uia;

// ---- describing controls ------------------------------------------------------------------------------------------
// Fills the window fields and whether the control may be looked at at all.
void set_window(Target& t, HWND top) {
    DWORD pid = 0;
    if (top) GetWindowThreadProcessId(top, &pid);
    t.blocked = !top || pid == GetCurrentProcessId() || is_elevated(pid);
    if (t.blocked) return;
    wchar_t cls[128] = {};
    GetClassNameW(top, cls, 128);
    t.window_class = narrow(cls);
    t.popup = t.window_class == "#32768" || t.window_class == "ComboLBox";
    t.app = tools::process_name_of(top);
    t.window = tools::window_title(top);
}

bool is_password(IUIAutomationElement* e) {
    BOOL pw = TRUE;  // if it cannot be told, treat it as one
    return FAILED(e->get_CurrentIsPassword(&pw)) || pw;
}

std::string name_of(IUIAutomationElement* e) {
    BSTR b = nullptr;
    e->get_CurrentName(&b);
    return clip_name(trim(take_bstr(b)));
}

// The text in a field; false when it cannot be read (or is far too long to compare).
bool value_of(IUIAutomationElement* e, std::string* out) {
    if (is_password(e)) return false;
    BSTR b = nullptr;
    ComPtr<IUIAutomationValuePattern> vp;
    ComPtr<IUIAutomationTextPattern> tp;
    ComPtr<IUIAutomationTextRange> range;
    if (SUCCEEDED(e->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&vp))) && vp && SUCCEEDED(vp->get_CurrentValue(&b))) {
    } else if (!(SUCCEEDED(e->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&tp))) && tp &&
                 SUCCEEDED(tp->get_DocumentRange(&range)) && range && SUCCEEDED(range->GetText(4001, &b)))) {
        return false;
    }
    *out = take_bstr(b);
    out->erase(std::remove(out->begin(), out->end(), '\r'), out->end());
    return out->size() <= 4000;
}

// The focused control and, for a readable field, its text.
bool focused(IUIAutomation* ua, Target* t, std::string* value) {
    HWND fg = GetForegroundWindow();
    set_window(*t, fg);
    if (t->blocked) return true;
    ComPtr<IUIAutomationElement> e;
    if (!ua || FAILED(ua->GetFocusedElement(&e)) || !e) return false;
    CONTROLTYPEID type = 0;
    e->get_CurrentControlType(&type);
    t->role = role_of(type);
    t->name = name_of(e.Get());
    t->password = is_password(e.Get());
    value->clear();
    // Terminal contents are never read; a field whose text cannot be read is not treated as a text field.
    if (!t->password && !tools::app::is_terminal_process(t->app) && !value_of(e.Get(), value) &&
        (t->role == "textbox" || t->role == "document" || t->role == "dropdown"))
        t->role = "element";
    return true;
}

// ---- input events -------------------------------------------------------------------------------------------------
// Typing keys carry no key code at all: only the fact that something was typed.
struct Event {
    enum Kind { Click, TypingDown, TypingUp, Enter, Tab, Shortcut } kind;
    POINT point{};
    bool right = false;
    DWORD time = 0;
    std::string keys;  // Shortcut only
};

std::mutex g_queue_mu;
std::deque<Event> g_queue;
HANDLE g_queue_event = nullptr;

void push(Event e) {
    {
        std::lock_guard<std::mutex> lk(g_queue_mu);
        if (g_queue.size() < 500) g_queue.push_back(std::move(e));
    }
    SetEvent(g_queue_event);
}

LRESULT CALLBACK mouse_hook(int code, WPARAM w, LPARAM l) {
    auto* m = reinterpret_cast<MSLLHOOKSTRUCT*>(l);
    // Injected input (including the assistant's own) is not the user doing something.
    if (code == HC_ACTION && !(m->flags & LLMHF_INJECTED) && (w == WM_LBUTTONDOWN || w == WM_RBUTTONDOWN)) {
        bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
        push({Event::Click, m->pt, (w == WM_RBUTTONDOWN) != swapped, m->time, {}});
    }
    return CallNextHookEx(nullptr, code, w, l);
}

std::string key_name(DWORD vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::string(1, (char)std::tolower((int)vk));
    if (vk >= VK_F1 && vk <= VK_F24) return "f" + std::to_string(vk - VK_F1 + 1);
    switch (vk) {
    case VK_RETURN: return "enter";
    case VK_TAB: return "tab";
    case VK_ESCAPE: return "escape";
    case VK_BACK: return "backspace";
    case VK_DELETE: return "delete";
    case VK_INSERT: return "insert";
    case VK_HOME: return "home";
    case VK_END: return "end";
    case VK_PRIOR: return "pageup";
    case VK_NEXT: return "pagedown";
    case VK_UP: return "up";
    case VK_DOWN: return "down";
    case VK_LEFT: return "left";
    case VK_RIGHT: return "right";
    case VK_SPACE: return "space";
    case VK_OEM_PLUS: return "plus";
    case VK_OEM_MINUS: return "minus";
    default: return {};
    }
}

bool makes_text(DWORD vk) {
    return (vk >= '0' && vk <= 'Z') || vk == VK_SPACE || vk == VK_BACK || vk == VK_DELETE || vk == VK_PACKET ||
           vk == VK_PROCESSKEY || (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) || (vk >= VK_OEM_1 && vk <= VK_OEM_102);
}

LRESULT CALLBACK keyboard_hook(int code, WPARAM w, LPARAM l) {
    auto* k = reinterpret_cast<KBDLLHOOKSTRUCT*>(l);
    if (code != HC_ACTION || (k->flags & LLKHF_INJECTED)) return CallNextHookEx(nullptr, code, w, l);
    auto held = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    bool ctrl = held(VK_CONTROL), alt = held(VK_MENU), shift = held(VK_SHIFT), win = held(VK_LWIN) || held(VK_RWIN);
    bool alt_gr = ctrl && held(VK_RMENU);
    bool chord = win || (!alt_gr && (ctrl || alt));
    DWORD vk = k->vkCode;
    if (w == WM_KEYUP || w == WM_SYSKEYUP) {
        if (makes_text(vk) && !chord) push({Event::TypingUp, {}, false, k->time, {}});
    } else if (w == WM_KEYDOWN || w == WM_SYSKEYDOWN) {
        std::string name = key_name(vk);
        if (!chord && vk == VK_TAB) push({Event::Tab, {}, false, k->time, {}});
        else if (!chord && !shift && vk == VK_RETURN) push({Event::Enter, {}, false, k->time, {}});
        else if (!chord && vk == VK_RETURN) push({Event::TypingDown, {}, false, k->time, {}});
        else if (!chord && makes_text(vk) && !(shift && vk == VK_INSERT)) push({Event::TypingDown, {}, false, k->time, {}});
        else if (!name.empty() && (chord || vk == VK_ESCAPE || (shift && vk == VK_INSERT)) && !(alt && vk == VK_TAB))  // alt+tab: clicks name their app
            push({Event::Shortcut, {}, false, k->time,
                  std::string(win ? "win+" : "") + (ctrl ? "ctrl+" : "") + (alt ? "alt+" : "") + (shift ? "shift+" : "") + name});
    }
    return CallNextHookEx(nullptr, code, w, l);
}

// ---- turning events into steps ------------------------------------------------------------------------------------
struct Shared {
    std::mutex mu;
    Session session;
    std::atomic<bool> done{false}, full{false};
};

void process(Shared& sh) {
    CoScope co;
    auto ua = automation();
    POINT last_point{};
    DWORD last_time = 0;
    bool last_right = false;
    for (;;) {
        Event ev;
        bool have = false;
        {
            std::lock_guard<std::mutex> lk(g_queue_mu);
            if (!g_queue.empty()) { ev = std::move(g_queue.front()); g_queue.pop_front(); have = true; }
        }
        if (!have) {
            if (sh.done) break;
            if (WaitForSingleObject(g_queue_event, 150) != WAIT_TIMEOUT) continue;
            // Idle: remember what the focused field holds before anything is typed into it.
            Target t;
            std::string value;
            if (focused(ua.Get(), &t, &value)) {
                std::lock_guard<std::mutex> lk(sh.mu);
                sh.session.focus(t, value);
            }
            continue;
        }
        Target t;
        std::string value;
        if (ev.kind == Event::Click) {
            bool twice = !ev.right && !last_right && ev.time - last_time <= GetDoubleClickTime() &&
                         std::abs(ev.point.x - last_point.x) <= GetSystemMetrics(SM_CXDOUBLECLK) &&
                         std::abs(ev.point.y - last_point.y) <= GetSystemMetrics(SM_CYDOUBLECLK);
            last_point = ev.point;
            last_time = twice ? 0 : ev.time;
            last_right = ev.right;
            if (target_at(ev.point, &t)) {
                std::lock_guard<std::mutex> lk(sh.mu);
                sh.session.click(t, ev.right ? Click::Right : twice ? Click::Double : Click::Left);
            }
        } else if (ev.kind == Event::Tab) {
            std::lock_guard<std::mutex> lk(sh.mu);
            sh.session.flush();
        } else {
            if (ev.kind == Event::TypingUp) Sleep(40);  // let the field take the key
            if (focused(ua.Get(), &t, &value)) {
                std::lock_guard<std::mutex> lk(sh.mu);
                if (ev.kind == Event::TypingDown) sh.session.focus(t, value);
                else if (ev.kind == Event::TypingUp) sh.session.typing(t, value);
                else if (ev.kind == Event::Enter) sh.session.enter(t);
                else sh.session.shortcut(t, ev.keys);
            }
        }
        std::lock_guard<std::mutex> lk(sh.mu);
        if (sh.session.full()) sh.full = true;
    }
    std::lock_guard<std::mutex> lk(sh.mu);
    sh.session.flush();
}

// ---- windows ------------------------------------------------------------------------------------------------------
constexpr int ID_SAVE = 1, ID_DISCARD = 2, ID_NAME = 3, ID_STATUS = 4;
constexpr UINT WM_APP_STOP = WM_APP + 1;  // wParam: discard

struct WindowState {
    bool closed = false, discard = false, saved = false;
    ULONGLONG deadline = 0;
    const Shared* shared = nullptr;                // indicator
    const Session* session = nullptr;              // review
    const tools::Registry* registry = nullptr;     // review
    HFONT font = nullptr;
};

void save_clicked(HWND h, WindowState& st) {
    wchar_t buf[80] = {};
    GetDlgItemTextW(h, ID_NAME, buf, 80);
    json steps = json::array();
    for (auto& s : st.session->steps()) steps.push_back({{"tool", s.tool}, {"args", s.args}});
    routines::Routine r, old;
    std::string err;
    if (!routines::parse({{"name", narrow(buf)}, {"steps", steps}}, *st.registry, r, &err)) {
        MessageBoxW(h, widen(err).c_str(), L"VoiceController", MB_OK | MB_ICONWARNING);
        return;
    }
    if (routines::find(r.name, old) &&
        MessageBoxW(h, L"A routine with that name exists. Replace it?", L"VoiceController", MB_YESNO | MB_DEFBUTTON2) != IDYES)
        return;
    if (!routines::upsert(r, &err)) {
        MessageBoxW(h, widen(err).c_str(), L"VoiceController", MB_OK | MB_ICONWARNING);
        return;
    }
    st.saved = st.closed = true;
}

LRESULT CALLBACK window_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* st = reinterpret_cast<WindowState*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    if (!st) return DefWindowProcW(h, m, w, l);
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(w) == ID_SAVE) {
            if (st->session) save_clicked(h, *st);
            else st->closed = true;  // indicator: "Done"
        } else if (LOWORD(w) == ID_DISCARD || LOWORD(w) == IDCANCEL) {
            st->discard = st->closed = true;
        }
        return 0;
    case WM_APP_STOP:
        st->discard = st->discard || w != 0;
        st->closed = true;
        return 0;
    case WM_TIMER: {
        ULONGLONG now = GetTickCount64();
        if (st->shared) {  // indicator
            if (now >= st->deadline || st->shared->full) st->closed = true;
            int left = st->deadline > now ? (int)((st->deadline - now) / 1000) : 0;
            wchar_t text[96];
            swprintf_s(text, L"● Watching what you do  -  %d:%02d left", left / 60, left % 60);
            SetDlgItemTextW(h, ID_STATUS, text);
        } else if (now >= st->deadline) {
            st->discard = st->closed = true;
        }
        return 0;
    }
    case WM_CLOSE:
        st->discard = st->closed = true;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

struct Layout {
    HWND window = nullptr;
    UINT dpi = 96;
    int s(int v) const { return MulDiv(v, (int)dpi, 96); }
    HWND add(const wchar_t* cls, const std::wstring& text, DWORD style, int x, int y, int w, int h, int id, HFONT font) const {
        HWND c = CreateWindowExW(0, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style, s(x), s(y), s(w), s(h), window,
                                 (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
        return c;
    }
};

Layout make_window(const wchar_t* title, DWORD ex, DWORD style, int width, int height, bool bottom_right, WindowState& st) {
    static std::once_flag once;
    std::call_once(once, [] {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = window_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"VoiceControllerTeach";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        RegisterClassExW(&wc);
    });
    Layout l;
    l.dpi = GetDpiForSystem();
    st.font = CreateFontW(-l.s(15), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    RECT wa{}, rc{0, 0, l.s(width), l.s(height)};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    AdjustWindowRectExForDpi(&rc, style, FALSE, ex, l.dpi);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    int x = bottom_right ? wa.right - ww - l.s(16) : (wa.left + wa.right - ww) / 2;
    int y = bottom_right ? wa.bottom - wh - l.s(16) : wa.top + l.s(8);
    l.window = CreateWindowExW(ex, L"VoiceControllerTeach", title, style, x, y, ww, wh, nullptr, nullptr, GetModuleHandleW(nullptr), &st);
    return l;
}

// Pumps messages until the window asks to close or `abort_event` is signalled.
void pump(HWND h, WindowState& st, HANDLE abort_event) {
    MSG msg;
    while (!st.closed) {
        DWORD r = MsgWaitForMultipleObjects(abort_event ? 1 : 0, &abort_event, FALSE, INFINITE, QS_ALLINPUT);
        if (abort_event && r == WAIT_OBJECT_0) { st.discard = st.closed = true; break; }
        while (!st.closed && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (!IsDialogMessageW(h, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }
}

// ---- one recording ------------------------------------------------------------------------------------------------
struct Recorder {
    std::mutex mu;
    std::thread thread;
    std::atomic<bool> busy{false}, recording{false};
    HWND indicator = nullptr;
    HANDLE abort = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ~Recorder() { stop_thread(); }
    void stop_thread() {
        std::lock_guard<std::mutex> lk(mu);
        SetEvent(abort);
        if (thread.joinable()) thread.join();
        ResetEvent(abort);
    }
};

Recorder& recorder() {
    static Recorder r;
    return r;
}

void run(Recorder& rec, std::string name, const tools::Registry* reg, std::promise<std::string> ready) {
    Shared shared;
    WindowState st;
    st.shared = &shared;
    st.deadline = GetTickCount64() + (ULONGLONG)kMaxSeconds * 1000;
    Layout ui = make_window(L"VoiceController - watching", WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, WS_POPUP | WS_BORDER,
                            520, 44, false, st);
    HHOOK mouse = nullptr, keys = nullptr;
    if (ui.window) {
        ui.add(L"STATIC", L"● Watching what you do", SS_LEFT, 12, 12, 310, 22, ID_STATUS, st.font);
        ui.add(L"BUTTON", L"Done", BS_PUSHBUTTON, 330, 7, 85, 30, ID_SAVE, st.font);
        ui.add(L"BUTTON", L"Discard", BS_PUSHBUTTON, 422, 7, 85, 30, ID_DISCARD, st.font);
        g_queue_event = g_queue_event ? g_queue_event : CreateEventW(nullptr, FALSE, FALSE, nullptr);
        { std::lock_guard<std::mutex> lk(g_queue_mu); g_queue.clear(); }
        mouse = SetWindowsHookExW(WH_MOUSE_LL, mouse_hook, GetModuleHandleW(nullptr), 0);
        keys = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard_hook, GetModuleHandleW(nullptr), 0);
    }
    if (!ui.window || !mouse || !keys) {
        if (mouse) UnhookWindowsHookEx(mouse);
        if (keys) UnhookWindowsHookEx(keys);
        if (ui.window) DestroyWindow(ui.window);
        DeleteObject(st.font);
        rec.busy = false;
        ready.set_value("Could not start watching (input hooks are not available).");
        return;
    }
    ShowWindow(ui.window, SW_SHOWNOACTIVATE);
    SetTimer(ui.window, 1, 200, nullptr);
    std::thread worker(process, std::ref(shared));
    rec.indicator = ui.window;
    rec.recording = true;
    ready.set_value({});

    pump(ui.window, st, rec.abort);

    UnhookWindowsHookEx(mouse);
    UnhookWindowsHookEx(keys);
    rec.recording = false;
    shared.done = true;
    SetEvent(g_queue_event);
    worker.join();
    { std::lock_guard<std::mutex> lk(g_queue_mu); g_queue.clear(); }
    DestroyWindow(ui.window);
    DeleteObject(st.font);
    if (!st.discard) review(shared.session, name, *reg, rec.abort);
    rec.busy = false;
}

std::string start(const std::string& name, const tools::Registry* reg) {
    Recorder& rec = recorder();
    std::lock_guard<std::mutex> lk(rec.mu);
    if (rec.busy) return "Error: already watching, or a review window is still open.";
    if (rec.thread.joinable()) rec.thread.join();
    rec.busy = true;
    std::promise<std::string> ready;
    auto result = ready.get_future();
    rec.thread = std::thread(run, std::ref(rec), name, reg, std::move(ready));
    std::string err = result.get();
    if (!err.empty()) return "Error: " + err;
    return "Watching. Tell the user to do the task now, then say 'stop watching' or press Done. It stops by itself after " +
           std::to_string(kMaxSeconds / 60) + " minutes.";
}

std::string stop(bool discard) {
    Recorder& rec = recorder();
    std::lock_guard<std::mutex> lk(rec.mu);
    if (!rec.recording) return "Error: not watching at the moment.";
    PostMessageW(rec.indicator, WM_APP_STOP, discard ? 1 : 0, 0);
    if (discard) return "Stopped and discarded.";
    return "Stopped. The recorded steps are in a window on screen, where the user names and saves them (or discards them). "
           "You are not given their contents.";
}

}  // namespace

bool target_at(POINT p, Target* t) {
    CoScope co;
    auto ua = automation();
    HWND at = WindowFromPoint(p);
    set_window(*t, at ? GetAncestor(at, GA_ROOT) : nullptr);
    if (t->blocked) return true;
    ComPtr<IUIAutomationElement> e;
    ComPtr<IUIAutomationTreeWalker> walker;
    if (!ua || FAILED(ua->ElementFromPoint(p, &e)) || !e || FAILED(ua->get_ControlViewWalker(&walker)) || !walker) return false;
    // A click often lands on a label inside the control: walk up to something app_snapshot would list.
    for (int depth = 0; e && depth < 5; ++depth) {
        if (is_password(e.Get())) { t->password = true; return true; }
        CONTROLTYPEID type = 0;
        e->get_CurrentControlType(&type);
        std::string role = role_of(type);
        if (role != "element") {
            t->role = role;
            t->name = name_of(e.Get());
            return true;
        }
        ComPtr<IUIAutomationElement> parent;
        if (FAILED(walker->GetParentElement(e.Get(), &parent))) break;
        e = parent;
    }
    return true;  // no usable control: the session says so in its notes
}

bool review(const Session& s, const std::string& suggested_name, const tools::Registry& reg, HANDLE abort_event) {
    WindowState st;
    st.session = &s;
    st.registry = &reg;
    st.deadline = GetTickCount64() + 10ull * 60 * 1000;
    Layout ui = make_window(L"VoiceController - review what was recorded", WS_EX_TOPMOST, WS_POPUP | WS_CAPTION | WS_SYSMENU, 620, 440,
                            true, st);
    if (!ui.window) { DeleteObject(st.font); return false; }
    ui.add(L"STATIC", L"Nothing is saved unless you press Save. Read the steps: they will be replayed as written.", SS_LEFT, 12, 10, 596,
           36, 0, st.font);
    std::string text = review_text(s), crlf;
    for (char c : text) {
        if (c == '\n') crlf += '\r';
        crlf += c;
    }
    ui.add(L"EDIT", widen(crlf), WS_BORDER | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE | ES_READONLY, 12, 50, 596, 290, 0, st.font);
    ui.add(L"STATIC", L"Name to say:", SS_LEFT, 12, 354, 90, 22, 0, st.font);
    HWND edit = ui.add(L"EDIT", widen(suggested_name), WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 106, 350, 502, 26, ID_NAME, st.font);
    SendMessageW(edit, EM_SETLIMITTEXT, 60, 0);
    HWND save = ui.add(L"BUTTON", L"Save", BS_PUSHBUTTON | WS_TABSTOP, 392, 392, 105, 34, ID_SAVE, st.font);
    ui.add(L"BUTTON", L"Discard", BS_DEFPUSHBUTTON | WS_TABSTOP, 503, 392, 105, 34, ID_DISCARD, st.font);
    if (s.steps().empty()) EnableWindow(save, FALSE);
    SetTimer(ui.window, 1, 1000, nullptr);
    ShowWindow(ui.window, SW_SHOW);
    SetForegroundWindow(ui.window);
    SetFocus(edit);
    pump(ui.window, st, abort_event);
    DestroyWindow(ui.window);
    DeleteObject(st.font);
    return st.saved;
}

void shutdown() { recorder().stop_thread(); }

}  // namespace vc::teach::win

namespace vc::tools {
void register_teach_tools(Registry& r) {
    const Registry* reg = &r;
    Tool start{"start_watching",
               "Teach by doing: when the user says 'watch what I do' (or wants to show you a task), record their clicks and typing "
               "as a routine they can replay later with run_routine. Records nothing until called.",
               schema_object({{"name", prop_string("Optional: what the user wants to call the routine")}}), Tier::Confirm,
               [reg](const json& a) {
                   return teach::win::start(a.contains("name") && a["name"].is_string() ? a["name"].get<std::string>() : "", reg);
               },
               [](const json&) { return std::string("Record your clicks and typing until you stop it"); }};
    // The user asking for it in their own words is the approval.
    start.auto_approve = [](const json&) {
        const CallContext* c = current_call();
        if (!c) return false;
        for (const char* w : {"watch", "record", "teach", "learn", "show you"})
            if (app::has_word(c->request, w)) return true;
        return false;
    };
    r.add(std::move(start));

    r.add({"stop_watching",
           "Stop recording what the user does (after start_watching). The steps are then shown to the user to save or discard.",
           schema_object({{"discard", prop_enum("Throw the recording away (default false)", {"true", "false"})}}), Tier::Safe,
           [](const json& a) {
               bool discard = a.contains("discard") &&
                              (a["discard"] == json(true) || a["discard"] == json("true"));
               return teach::win::stop(discard);
           },
           nullptr});
}
}  // namespace vc::tools
