#include "linux/desktop_x11.h"

#include <dlfcn.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "util.h"

#ifdef VC_HAVE_X11
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#ifdef VC_HAVE_XTEST
#include <X11/extensions/XTest.h>
#endif
#ifdef VC_HAVE_XINPUT2
#include <X11/extensions/XInput2.h>
#endif
#endif

namespace vc::desk::x11 {

Box work_area(const Box& b, int screen_w, int screen_h, const std::vector<Strut>& struts) {
    int x0 = b.x, y0 = b.y, x1 = b.x + b.w, y1 = b.y + b.h;
    auto overlaps = [](int a0, int a1, int c0, int c1) { return a0 < c1 && c0 <= a1; };  // strut ends are inclusive
    for (const Strut& s : struts) {
        if (s.left > b.x && s.left < b.x + b.w && overlaps(s.left_y0, s.left_y1, b.y, b.y + b.h)) x0 = std::max(x0, s.left);
        int right = screen_w - s.right;
        if (s.right > 0 && right > b.x && right < b.x + b.w && overlaps(s.right_y0, s.right_y1, b.y, b.y + b.h))
            x1 = std::min(x1, right);
        if (s.top > b.y && s.top < b.y + b.h && overlaps(s.top_x0, s.top_x1, b.x, b.x + b.w)) y0 = std::max(y0, s.top);
        int bottom = screen_h - s.bottom;
        if (s.bottom > 0 && bottom > b.y && bottom < b.y + b.h && overlaps(s.bottom_x0, s.bottom_x1, b.x, b.x + b.w))
            y1 = std::min(y1, bottom);
    }
    if (x1 <= x0 || y1 <= y0) return b;
    return {x0, y0, x1 - x0, y1 - y0};
}

#ifdef VC_HAVE_X11
namespace {

std::recursive_mutex g_x_mu;  // the X error handler is process-wide
int ignore_errors(::Display*, XErrorEvent*) { return 0; }

// One connection per operation; windows may vanish at any time, which must not end the app.
struct Conn {
    std::unique_lock<std::recursive_mutex> lock{g_x_mu};
    ::Display* d = XOpenDisplay(nullptr);
    XErrorHandler old = nullptr;
    Conn() {
        if (d) old = XSetErrorHandler(ignore_errors);
    }
    ~Conn() {
        if (!d) return;
        XSync(d, False);
        XSetErrorHandler(old);
        XCloseDisplay(d);
    }
    Conn(const Conn&) = delete;
    Conn& operator=(const Conn&) = delete;
    ::Window root() const { return DefaultRootWindow(d); }
    Atom atom(const char* n) const { return XInternAtom(d, n, False); }

    std::vector<unsigned long> longs(::Window w, const char* prop) const {
        Atom type = 0;
        int format = 0;
        unsigned long n = 0, after = 0;
        unsigned char* data = nullptr;
        std::vector<unsigned long> out;
        if (XGetWindowProperty(d, w, atom(prop), 0, 4096, False, AnyPropertyType, &type, &format, &n, &after, &data) == Success &&
            data && format == 32)
            for (unsigned long i = 0; i < n; ++i) out.push_back(reinterpret_cast<unsigned long*>(data)[i]);
        if (data) XFree(data);
        return out;
    }
    std::string text(::Window w, const char* prop) const {
        Atom type = 0;
        int format = 0;
        unsigned long n = 0, after = 0;
        unsigned char* data = nullptr;
        std::string out;
        if (XGetWindowProperty(d, w, atom(prop), 0, 1024, False, AnyPropertyType, &type, &format, &n, &after, &data) == Success &&
            data && format == 8)
            out.assign(reinterpret_cast<char*>(data), n);
        if (data) XFree(data);
        return out;
    }
    bool has_atom(const std::vector<unsigned long>& list, const char* name) const {
        return std::find(list.begin(), list.end(), atom(name)) != list.end();
    }
    void client_message(::Window w, const char* type, long a, long b = 0, long c = 0, long dd = 0, long e = 0) const {
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = w;
        ev.xclient.message_type = atom(type);
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = a;
        ev.xclient.data.l[1] = b;
        ev.xclient.data.l[2] = c;
        ev.xclient.data.l[3] = dd;
        ev.xclient.data.l[4] = e;
        XSendEvent(d, root(), False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
        XFlush(d);
    }
};

constexpr const char* kNoDisplay = "cannot reach an X display (set DISPLAY, or run under XWayland)";

std::string proc_comm(int pid) {
    std::ifstream f("/proc/" + std::to_string(pid) + "/comm");
    std::string s;
    std::getline(f, s);
    return s;
}

bool other_user(int pid) {
    struct stat st{};
    return pid > 0 && stat(("/proc/" + std::to_string(pid)).c_str(), &st) == 0 && st.st_uid != getuid();
}

std::vector<unsigned long> extents(const Conn& c, ::Window w, const char* prop) {
    auto v = c.longs(w, prop);
    v.resize(4, 0);  // left, right, top, bottom
    return v;
}

bool client_box(const Conn& c, ::Window w, Box* out) {
    ::Window root = 0, child = 0;
    int x = 0, y = 0;
    unsigned int width = 0, height = 0, border = 0, depth = 0;
    if (!XGetGeometry(c.d, w, &root, &x, &y, &width, &height, &border, &depth)) return false;
    if (!XTranslateCoordinates(c.d, w, c.root(), 0, 0, &x, &y, &child)) return false;
    *out = {x, y, (int)width, (int)height};
    return true;
}

bool describe(const Conn& c, ::Window id, Window* w) {
    auto types = c.longs(id, "_NET_WM_WINDOW_TYPE");
    for (const char* t : {"_NET_WM_WINDOW_TYPE_DESKTOP", "_NET_WM_WINDOW_TYPE_DOCK", "_NET_WM_WINDOW_TYPE_TOOLBAR",
                          "_NET_WM_WINDOW_TYPE_MENU", "_NET_WM_WINDOW_TYPE_SPLASH", "_NET_WM_WINDOW_TYPE_NOTIFICATION"})
        if (c.has_atom(types, t)) return false;
    w->id = id;
    w->title = c.text(id, "_NET_WM_NAME");
    if (w->title.empty()) w->title = c.text(id, "WM_NAME");
    if (w->title.empty()) return false;
    auto pid = c.longs(id, "_NET_WM_PID");
    w->pid = pid.empty() ? 0 : (int)pid[0];
    w->process = proc_comm(w->pid);
    w->own = w->pid == getpid();
    w->protected_ = other_user(w->pid);
    XClassHint hint{};
    if (XGetClassHint(c.d, id, &hint)) {
        if (hint.res_class) w->window_class = hint.res_class;
        if (hint.res_name) XFree(hint.res_name);
        if (hint.res_class) XFree(hint.res_class);
    }
    if (w->process.empty()) w->process = to_lower(w->window_class);
    auto state = c.longs(id, "_NET_WM_STATE");
    w->minimized = c.has_atom(state, "_NET_WM_STATE_HIDDEN");
    w->maximized = c.has_atom(state, "_NET_WM_STATE_MAXIMIZED_VERT") && c.has_atom(state, "_NET_WM_STATE_MAXIMIZED_HORZ");
    ::Window owner = 0;
    w->dialog = c.has_atom(types, "_NET_WM_WINDOW_TYPE_DIALOG") || c.has_atom(state, "_NET_WM_STATE_MODAL") ||
                (XGetTransientForHint(c.d, id, &owner) && owner && owner != c.root());
    Box b;
    if (!client_box(c, id, &b)) return false;
    auto net = extents(c, id, "_NET_FRAME_EXTENTS"), gtk = extents(c, id, "_GTK_FRAME_EXTENTS");
    b.x += (int)gtk[0] - (int)net[0];
    b.y += (int)gtk[2] - (int)net[2];
    b.w += (int)(net[0] + net[1]) - (int)(gtk[0] + gtk[1]);
    b.h += (int)(net[2] + net[3]) - (int)(gtk[2] + gtk[3]);
    w->frame = b;
    return true;
}

std::vector<unsigned long> client_list(const Conn& c) {
    auto v = c.longs(c.root(), "_NET_CLIENT_LIST_STACKING");  // bottom to top
    if (v.empty()) v = c.longs(c.root(), "_NET_CLIENT_LIST");
    std::reverse(v.begin(), v.end());
    return v;
}

void set_maximized(const Conn& c, ::Window w, bool on) {
    c.client_message(w, "_NET_WM_STATE", on ? 1 : 0, (long)c.atom("_NET_WM_STATE_MAXIMIZED_VERT"),
                     (long)c.atom("_NET_WM_STATE_MAXIMIZED_HORZ"), 2);
}

#ifdef VC_HAVE_XTEST
void tap(const Conn& c, KeyCode kc) {
    XTestFakeKeyEvent(c.d, kc, True, 0);
    XTestFakeKeyEvent(c.d, kc, False, 0);
}

// XTest presses physical buttons; find the one that currently means logical `logical` (left-handed mice swap them).
unsigned int physical_button(const Conn& c, unsigned int logical) {
    unsigned char map[32];
    int n = XGetPointerMapping(c.d, map, 32);
    for (int i = 0; i < n; ++i)
        if (map[i] == logical) return (unsigned)i + 1;
    return logical;
}

void move_to(const Conn& c, int x, int y) {
    XTestFakeMotionEvent(c.d, -1, x, y, 0);
    XFlush(c.d);
}

void button(const Conn& c, unsigned int b, bool down) {
    XTestFakeButtonEvent(c.d, b, down ? True : False, 0);
    XFlush(c.d);
}
#endif

}  // namespace

bool available() {
    Conn c;
    return c.d != nullptr;
}

std::vector<Window> windows(std::string* err) {
    Conn c;
    std::vector<Window> out;
    if (!c.d) {
        if (err) *err = kNoDisplay;
        return out;
    }
    for (unsigned long id : client_list(c)) {
        Window w;
        if (describe(c, id, &w)) out.push_back(std::move(w));
    }
    return out;
}

std::uint64_t active() {
    Conn c;
    if (!c.d) return 0;
    auto v = c.longs(c.root(), "_NET_ACTIVE_WINDOW");
    return v.empty() ? 0 : v[0];
}

bool activate(std::uint64_t id, std::string* err) {
    Conn c;
    if (!c.d) { *err = kNoDisplay; return false; }
    XMapRaised(c.d, (::Window)id);
    c.client_message((::Window)id, "_NET_ACTIVE_WINDOW", 2 /* from a pager */);
    for (int i = 0; i < 20; ++i) {
        auto v = c.longs(c.root(), "_NET_ACTIVE_WINDOW");
        if (!v.empty() && v[0] == id) return true;
        usleep(20000);
    }
    *err = "the window manager did not bring that window to the front";
    return false;
}

bool minimize(std::uint64_t id, std::string* err) {
    Conn c;
    if (!c.d) { *err = kNoDisplay; return false; }
    if (XIconifyWindow(c.d, (::Window)id, DefaultScreen(c.d))) return true;
    *err = "the window could not be minimized";
    return false;
}

bool maximize(std::uint64_t id, bool on, std::string* err) {
    Conn c;
    if (!c.d) { *err = kNoDisplay; return false; }
    if (on) XMapRaised(c.d, (::Window)id);
    set_maximized(c, (::Window)id, on);
    return true;
}

bool close(std::uint64_t id, std::string* err) {
    Conn c;
    if (!c.d) { *err = kNoDisplay; return false; }
    c.client_message((::Window)id, "_NET_CLOSE_WINDOW", 0, 2);
    return true;
}

bool place(std::uint64_t id, const Box& f, std::string* err) {
    Conn c;
    if (!c.d) { *err = kNoDisplay; return false; }
    ::Window w = (::Window)id;
    XMapRaised(c.d, w);  // a minimized window has to come back first
    set_maximized(c, w, false);
    XSync(c.d, False);
    usleep(40000);
    auto net = extents(c, w, "_NET_FRAME_EXTENTS"), gtk = extents(c, w, "_GTK_FRAME_EXTENTS");
    long x = f.x + (long)net[0] - (long)gtk[0], y = f.y + (long)net[2] - (long)gtk[2];
    long width = f.w - (long)(net[0] + net[1]) + (long)(gtk[0] + gtk[1]);
    long height = f.h - (long)(net[2] + net[3]) + (long)(gtk[2] + gtk[3]);
    // StaticGravity (10): x, y position the client area itself. Bits 8-11 say which values are set, 12-13 the source.
    c.client_message(w, "_NET_MOVERESIZE_WINDOW", 10 | (0xF << 8) | (2 << 12), x, y, std::max(1L, width), std::max(1L, height));
    return true;
}

std::vector<Monitor> monitors() {
    Conn c;
    std::vector<Monitor> out;
    if (!c.d) return out;
    const int screen = DefaultScreen(c.d), sw = DisplayWidth(c.d, screen), sh = DisplayHeight(c.d, screen);

    // libXrandr is part of every X desktop; loading it at run time keeps it out of the build and package dependencies.
    struct MonitorInfo {  // XRRMonitorInfo
        Atom name;
        Bool primary, automatic;
        int noutput, x, y, width, height, mwidth, mheight;
        unsigned long* outputs;
    };
    using Get = MonitorInfo* (*)(::Display*, ::Window, Bool, int*);
    using Free = void (*)(MonitorInfo*);
    static void* lib = dlopen("libXrandr.so.2", RTLD_NOW | RTLD_LOCAL);
    if (lib) {
        auto get = reinterpret_cast<Get>(dlsym(lib, "XRRGetMonitors"));
        auto release = reinterpret_cast<Free>(dlsym(lib, "XRRFreeMonitors"));
        int n = 0;
        if (get && release)
            if (MonitorInfo* m = get(c.d, c.root(), True, &n)) {
                for (int i = 0; i < n; ++i)
                    out.push_back({{m[i].x, m[i].y, m[i].width, m[i].height}, {}, m[i].primary != 0});
                release(m);
            }
    }
    if (out.empty()) out.push_back({{0, 0, sw, sh}, {}, true});

    std::vector<Strut> struts;
    for (unsigned long id : client_list(c)) {
        auto v = c.longs((::Window)id, "_NET_WM_STRUT_PARTIAL");
        if (v.size() < 12) continue;
        auto at = [&](int i) { return (int)v[i]; };
        struts.push_back({at(0), at(1), at(2), at(3), at(4), at(5), at(6), at(7), at(8), at(9), at(10), at(11)});
    }
    // GNOME's own bar has no strut window; it only shows in _NET_WORKAREA (one rectangle per virtual desktop).
    auto wa = c.longs(c.root(), "_NET_WORKAREA");
    auto desktop_no = c.longs(c.root(), "_NET_CURRENT_DESKTOP");
    size_t at = desktop_no.empty() ? 0 : desktop_no[0] * 4;
    if (at + 4 > wa.size()) at = 0;
    for (auto& m : out) {
        m.work = work_area(m.bounds, sw, sh, struts);
        if (wa.size() < at + 4) continue;
        int x0 = std::max(m.work.x, (int)wa[at]), y0 = std::max(m.work.y, (int)wa[at + 1]);
        int x1 = std::min(m.work.x + m.work.w, (int)(wa[at] + wa[at + 2]));
        int y1 = std::min(m.work.y + m.work.h, (int)(wa[at + 1] + wa[at + 3]));
        if (x1 - x0 > m.work.w / 2 && y1 - y0 > m.work.h / 2) m.work = {x0, y0, x1 - x0, y1 - y0};
    }
    std::sort(out.begin(), out.end(), [](const Monitor& a, const Monitor& b) {
        return a.bounds.x != b.bounds.x ? a.bounds.x < b.bounds.x : a.bounds.y < b.bounds.y;
    });
    return out;
}

bool owns_point(int pid, int x, int y) {
    Conn c;
    if (!c.d || pid <= 0) return false;
    // Walk down from the root to the window under the point; a window manager frame has the client inside it.
    ::Window at = c.root();
    for (int depth = 0; depth < 8; ++depth) {
        int wx = 0, wy = 0;
        ::Window child = 0;
        if (!XTranslateCoordinates(c.d, c.root(), at, x, y, &wx, &wy, &child) || !child) break;
        at = child;
        auto p = c.longs(at, "_NET_WM_PID");
        if (!p.empty()) return (int)p[0] == pid;
    }
    return false;
}

#ifdef VC_HAVE_XTEST
namespace {
constexpr const char* kNoXTest = "cannot send input: no X display";
}

bool click(int x, int y, MouseButton b, int count, std::string* err) {
    Conn c;
    if (!c.d) { *err = kNoXTest; return false; }
    unsigned int btn = physical_button(c, b == MouseButton::Right ? 3 : 1);
    move_to(c, x, y);
    usleep(40000);
    for (int i = 0; i < count; ++i) {
        button(c, btn, true);
        button(c, btn, false);
        usleep(60000);
    }
    return true;
}

bool drag(int x0, int y0, int x1, int y1, const StillOk& still_ok, std::string* err) {
    Conn c;
    if (!c.d) { *err = kNoXTest; return false; }
    unsigned int btn = physical_button(c, 1);
    move_to(c, x0, y0);
    usleep(60000);
    button(c, btn, true);
    usleep(120000);
    bool aborted = false;
    for (int i = 1; i <= 20 && !aborted; ++i) {
        move_to(c, x0 + (x1 - x0) * i / 20, y0 + (y1 - y0) * i / 20);
        usleep(15000);
        aborted = still_ok && !still_ok();
    }
    if (aborted) {  // Escape cancels the drag before the button is released
        KeyCode esc = XKeysymToKeycode(c.d, XK_Escape);
        if (esc) tap(c, esc);
    }
    usleep(80000);
    button(c, btn, false);
    if (aborted) err->clear();
    return !aborted;
}

std::string key(const tools::uniximpl::Hotkey& h) {
    Conn c;
    if (!c.d) return kNoXTest;
    auto code = [&](const std::string& name) -> KeyCode {
        return name.empty() ? 0 : XKeysymToKeycode(c.d, XStringToKeysym(name.c_str()));
    };
    std::vector<KeyCode> mods;
    for (auto& m : h.mods) {
        KeyCode kc = code(tools::uniximpl::x11_modifier_keysym(m));
        if (!kc) return "unsupported modifier '" + m + "'";
        mods.push_back(kc);
    }
    KeyCode kc = 0;
    if (!h.key.empty()) {
        kc = code(tools::uniximpl::x11_keysym_for_key(h.key));
        if (!kc) return "unknown key '" + h.key + "'";
    }
    for (KeyCode m : mods) XTestFakeKeyEvent(c.d, m, True, 0);
    if (kc) tap(c, kc);
    for (auto it = mods.rbegin(); it != mods.rend(); ++it) XTestFakeKeyEvent(c.d, *it, False, 0);
    XFlush(c.d);
    return "";
}

std::string type(const std::string& utf8, const StillOk& still_ok) {
    Conn c;
    if (!c.d) return kNoXTest;
    XkbStateRec state{};
    XkbGetState(c.d, XkbUseCoreKbd, &state);
    const int group = state.group;
    const KeyCode shift = XKeysymToKeycode(c.d, XK_Shift_L);

    // A key with nothing on it is borrowed for characters the keyboard layout cannot produce (accents, emoji).
    int spare = 0, lo = 0, hi = 0, per = 0;
    XDisplayKeycodes(c.d, &lo, &hi);
    if (KeySym* map = XGetKeyboardMapping(c.d, (KeyCode)lo, hi - lo + 1, &per)) {
        for (int kc = hi; kc >= lo && !spare; --kc) {
            bool used = false;
            for (int i = 0; i < per; ++i) used = used || map[(kc - lo) * per + i] != NoSymbol;
            if (!used) spare = kc;
        }
        XFree(map);
    }
    bool borrowed = false;
    std::string error;
    int sent = 0;
    for (wchar_t wc : widen(utf8)) {
        const std::uint32_t cp = (std::uint32_t)wc;
        if (cp == '\r') continue;
        if (sent++ % 20 == 0 && still_ok && !still_ok()) {
            error = "stopped typing (cancelled or the focus moved).";
            break;
        }
        const KeySym sym = cp == '\n' ? XK_Return : cp == '\t' ? XK_Tab : cp < 0x100 ? (KeySym)cp : (KeySym)(0x01000000u | cp);
        KeyCode kc = XKeysymToKeycode(c.d, sym);
        bool need_shift = false;
        if (kc && XkbKeycodeToKeysym(c.d, kc, group, 0) != sym) {
            if (XkbKeycodeToKeysym(c.d, kc, group, 1) == sym) need_shift = true;
            else kc = 0;
        }
        if (!kc) {
            if (!spare) { error = "the keyboard layout cannot produce some of those characters."; break; }
            KeySym both[2] = {sym, sym};
            XChangeKeyboardMapping(c.d, spare, 2, both, 1);
            XSync(c.d, False);
            usleep(15000);  // programs have to pick up the new mapping before the key arrives
            kc = (KeyCode)spare;
            borrowed = true;
        }
        if (need_shift) XTestFakeKeyEvent(c.d, shift, True, 0);
        tap(c, kc);
        if (need_shift) XTestFakeKeyEvent(c.d, shift, False, 0);
        XFlush(c.d);
        usleep(kc == spare ? 15000 : 1000);
    }
    if (borrowed) {
        usleep(50000);
        KeySym none[2] = {NoSymbol, NoSymbol};
        XChangeKeyboardMapping(c.d, spare, 2, none, 1);
        XSync(c.d, False);
    }
    return error;
}

std::string scroll(const tools::uniximpl::ScrollSpec& s) {
    Conn c;
    if (!c.d) return kNoXTest;
    unsigned int b = s.direction == "up" ? 4 : s.direction == "down" ? 5 : s.direction == "left" ? 6 : 7;
    for (int i = 0; i < s.amount; ++i) {
        button(c, b, true);
        button(c, b, false);
        usleep(8000);
    }
    return "";
}
#else
namespace {
constexpr const char* kNoXTest = "input is not available (built without XTest)";
}
bool click(int, int, MouseButton, int, std::string* err) { *err = kNoXTest; return false; }
bool drag(int, int, int, int, const StillOk&, std::string* err) { *err = kNoXTest; return false; }
std::string key(const tools::uniximpl::Hotkey&) { return kNoXTest; }
std::string type(const std::string&, const StillOk&) { return kNoXTest; }
std::string scroll(const tools::uniximpl::ScrollSpec&) { return kNoXTest; }
#endif

#ifdef VC_HAVE_XINPUT2
namespace {
// The hotkey name of a key, and whether pressing it on its own puts text in a field.
std::string key_name_for_keysym(KeySym s, bool* text) {
    *text = false;
    if ((s >= XK_a && s <= XK_z) || (s >= XK_0 && s <= XK_9)) { *text = true; return std::string(1, (char)s); }
    if (s >= XK_F1 && s <= XK_F24) return "f" + std::to_string(s - XK_F1 + 1);
    switch (s) {
        case XK_Return: case XK_KP_Enter: return "enter";
        case XK_Tab: case XK_ISO_Left_Tab: return "tab";
        case XK_Escape: return "escape";
        case XK_BackSpace: *text = true; return "backspace";
        case XK_Delete: *text = true; return "delete";
        case XK_Insert: return "insert";
        case XK_Home: return "home";
        case XK_End: return "end";
        case XK_Prior: return "pageup";
        case XK_Next: return "pagedown";
        case XK_Up: return "up";
        case XK_Down: return "down";
        case XK_Left: return "left";
        case XK_Right: return "right";
        case XK_space: *text = true; return "space";
        case XK_plus: case XK_equal: *text = true; return "plus";
        case XK_minus: *text = true; return "minus";
        default: break;
    }
    // Other printable keys (punctuation, accented letters, the number pad) type text.
    *text = (s >= 0x20 && s <= 0xFF) || (s >= XK_KP_Multiply && s <= XK_KP_9) || (s >= 0x01000000 && s <= 0x0110FFFF);
    return "";
}
}  // namespace

std::function<void()> observe(std::function<void(const InputEvent&)> sink, std::string* err) {
    ::Display* d = XOpenDisplay(nullptr);
    int opcode = 0, event = 0, error = 0, major = 2, minor = 1;
    if (!d || !XQueryExtension(d, "XInputExtension", &opcode, &event, &error) || XIQueryVersion(d, &major, &minor) != Success) {
        if (d) XCloseDisplay(d);
        *err = "watching needs an X11 session with XInput 2.";
        return {};
    }
    // Input injected through XTest (including the assistant's own) is not the user doing something.
    std::set<int> injected;
    int n = 0;
    if (XIDeviceInfo* info = XIQueryDevice(d, XIAllDevices, &n)) {
        for (int i = 0; i < n; ++i)
            if (std::strstr(info[i].name, "XTEST")) injected.insert(info[i].deviceid);
        XIFreeDeviceInfo(info);
    }
    unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {};
    XIEventMask mask{XIAllMasterDevices, sizeof(bits), bits};
    XISetMask(bits, XI_RawKeyPress);
    XISetMask(bits, XI_RawKeyRelease);
    XISetMask(bits, XI_RawButtonPress);
    XISelectEvents(d, DefaultRootWindow(d), &mask, 1);
    XFlush(d);

    auto stop = std::make_shared<std::atomic<bool>>(false);
    auto thread = std::make_shared<std::thread>([d, opcode, injected, stop, sink = std::move(sink)] {
        auto held = [d](std::initializer_list<KeySym> syms) {
            char keys[32] = {};
            XQueryKeymap(d, keys);
            for (KeySym s : syms) {
                KeyCode kc = XKeysymToKeycode(d, s);
                if (kc && (keys[kc / 8] & (1 << (kc % 8)))) return true;
            }
            return false;
        };
        while (!*stop) {
            if (!XPending(d)) {
                pollfd p{ConnectionNumber(d), POLLIN, 0};
                poll(&p, 1, 100);
                continue;
            }
            XEvent ev;
            XNextEvent(d, &ev);
            if (ev.xcookie.type != GenericEvent || ev.xcookie.extension != opcode || !XGetEventData(d, &ev.xcookie)) continue;
            const auto* raw = static_cast<XIRawEvent*>(ev.xcookie.data);
            const int type = ev.xcookie.evtype;
            if (!injected.count(raw->sourceid)) {
                InputEvent out{};
                out.time_ms = raw->time;
                if (type == XI_RawButtonPress) {
                    unsigned char map[32];
                    int count = XGetPointerMapping(d, map, 32);
                    int b = raw->detail >= 1 && raw->detail <= count ? map[raw->detail - 1] : raw->detail;
                    ::Window r = 0, child = 0;
                    int wx = 0, wy = 0;
                    unsigned int m = 0;
                    if ((b == 1 || b == 3) && XQueryPointer(d, DefaultRootWindow(d), &r, &child, &out.x, &out.y, &wx, &wy, &m)) {
                        out.kind = InputEvent::Click;
                        out.right = b == 3;
                        sink(out);
                    }
                } else {
                    KeySym sym = XkbKeycodeToKeysym(d, (KeyCode)raw->detail, 0, 0);
                    bool text_key = false;
                    std::string name = key_name_for_keysym(sym, &text_key);
                    if (classify_key(name, text_key, type == XI_RawKeyPress, held({XK_Control_L, XK_Control_R}),
                                     held({XK_Alt_L, XK_Alt_R}), held({XK_Shift_L, XK_Shift_R}),
                                     held({XK_Super_L, XK_Super_R}), "win", &out))
                        sink(out);
                }
            }
            XFreeEventData(d, &ev.xcookie);
        }
    });
    return [stop, thread, d] {
        *stop = true;
        if (thread->joinable()) thread->join();
        XCloseDisplay(d);
    };
}
#else
std::function<void()> observe(std::function<void(const InputEvent&)>, std::string* err) {
    *err = "watching is not available (built without XInput 2).";
    return {};
}
#endif

#else  // !VC_HAVE_X11

namespace {
constexpr const char* kNone = "window control is not available (built without X11)";
}
bool available() { return false; }
std::vector<Window> windows(std::string* err) { if (err) *err = kNone; return {}; }
std::uint64_t active() { return 0; }
bool activate(std::uint64_t, std::string* err) { *err = kNone; return false; }
bool minimize(std::uint64_t, std::string* err) { *err = kNone; return false; }
bool maximize(std::uint64_t, bool, std::string* err) { *err = kNone; return false; }
bool close(std::uint64_t, std::string* err) { *err = kNone; return false; }
bool place(std::uint64_t, const Box&, std::string* err) { *err = kNone; return false; }
std::vector<Monitor> monitors() { return {}; }
bool owns_point(int, int, int) { return false; }
bool click(int, int, MouseButton, int, std::string* err) { *err = kNone; return false; }
bool drag(int, int, int, int, const StillOk&, std::string* err) { *err = kNone; return false; }
std::string key(const tools::uniximpl::Hotkey&) { return kNone; }
std::string type(const std::string&, const StillOk&) { return kNone; }
std::string scroll(const tools::uniximpl::ScrollSpec&) { return kNone; }
std::function<void()> observe(std::function<void(const InputEvent&)>, std::string* err) { *err = kNone; return {}; }

#endif

}  // namespace vc::desk::x11
