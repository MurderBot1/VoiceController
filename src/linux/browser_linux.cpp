// Linux browser tools (A12 browser-unix): AT-SPI2 over the accessibility D-Bus (GDBus/GLib) against the user's real
// Chrome / Chromium / Firefox / Edge / Brave window, with click and keyboard injection via XTest (or xdotool) on X11.
// Wayland: AT-SPI still works for reading and accessibility actions; coordinate clicks and key injection are not
// available (the errors say so). Without GLib/GIO the tools compile as stubs reporting accessibility unavailable.
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifdef VC_HAVE_GIO
#include <gio/gio.h>
#endif
#ifdef VC_HAVE_X11
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#ifdef VC_HAVE_XTEST
#include <X11/extensions/XTest.h>
#endif
#endif

#include "posix/browser_common.h"
#include "posix/tools_unix_common.h"
#include "tools/builtin.h"
#include "util.h"

namespace vc::tools::browser {

#ifdef VC_HAVE_GIO
using namespace vc::tools::uniximpl;
namespace {

// AT-SPI state bits (AtspiStateType).
constexpr guint kStateActive = 1;
constexpr guint kStateDefunct = 6;
constexpr guint kStateSelected = 23;
constexpr guint kStateShowing = 25;
constexpr guint kStateVisible = 30;
// AT-SPI roles (AtspiRole).
constexpr guint32 kRoleDialog = 16;
constexpr guint32 kRoleFrame = 23;
constexpr guint32 kRoleWindow = 69;
constexpr guint32 kRoleDocFrame = 82;
constexpr guint32 kRoleDocWeb = 95;
constexpr guint32 kRolePageTab = 37;
constexpr guint32 kRoleEntry = 79;
constexpr guint32 kRolePassText = 40;
constexpr guint32 kRoleCombo = 11;
constexpr guint32 kRoleStatic = 116;
constexpr guint32 kRoleHeading = 83;
constexpr guint32 kRoleLabel = 29;
constexpr guint32 kRoleParagraph = 73;
constexpr guint32 kRoleText = 61;
constexpr guint32 kRoleSentinel = 0xFFFFFFFFu;

struct AtspiRef {
    std::string bus;   // unique D-Bus name of the application on the accessibility bus
    std::string path;  // object path
};

SnapshotCache<AtspiRef>& cache() {
    static SnapshotCache<AtspiRef> c;
    return c;
}

// ---- accessibility D-Bus connection ------------------------------------------------------------------------------
struct Bus {
    GDBusConnection* session = nullptr;
    GDBusConnection* a11y = nullptr;
    ~Bus() {
        if (a11y) g_object_unref(a11y);
        if (session) g_object_unref(session);
    }
};

GVariant* dbus_call(GDBusConnection* c, const std::string& dest, const std::string& path, const std::string& iface,
                    const std::string& method, GVariant* params, const GVariantType* reply_type, int timeout_ms = 3000) {
    if (!c) {
        if (params) g_variant_unref(g_variant_ref_sink(params));
        return nullptr;
    }
    GError* e = nullptr;
    GVariant* r = g_dbus_connection_call_sync(c, dest.c_str(), path.c_str(), iface.c_str(), method.c_str(), params,
                                              reply_type, G_DBUS_CALL_FLAGS_NONE, timeout_ms, nullptr, &e);
    if (e) g_error_free(e);
    return r;
}

bool open_bus(Bus* b, std::string* err) {
    GError* e = nullptr;
    b->session = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &e);
    if (!b->session) {
        if (e) g_error_free(e);
        *err = "cannot connect to the session D-Bus.";
        return false;
    }
    // Ask the accessibility bus launcher to enable accessibility (GNOME / GTK / Qt / Chromium honor this).
    GVariant* en = dbus_call(b->session, "org.a11y.Bus", "/org/a11y/bus", "org.freedesktop.DBus.Properties", "Set",
                             g_variant_new("(ssv)", "org.a11y.Status", "IsEnabled", g_variant_new_boolean(TRUE)),
                             G_VARIANT_TYPE("()"), 1500);
    if (en) g_variant_unref(en);

    std::string address;
    GVariant* ar = dbus_call(b->session, "org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress", nullptr,
                             G_VARIANT_TYPE("(s)"), 2000);
    if (ar) {
        const char* s = nullptr;
        g_variant_get(ar, "(&s)", &s);
        if (s) address = s;
        g_variant_unref(ar);
    }
    if (address.empty()) {
        *err = "AT-SPI accessibility is not available (the accessibility bus could not be reached). Enable "
               "accessibility in your desktop settings and restart the browser.";
        return false;
    }
    e = nullptr;
    b->a11y = g_dbus_connection_new_for_address_sync(
        address.c_str(),
        (GDBusConnectionFlags)(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                               G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
        nullptr, nullptr, &e);
    if (!b->a11y) {
        if (e) g_error_free(e);
        *err = "cannot connect to the AT-SPI accessibility bus.";
        return false;
    }
    return true;
}

// ---- AT-SPI object helpers ---------------------------------------------------------------------------------------
GVariant* dbus_get_prop(GDBusConnection* c, const AtspiRef& ref, const char* iface, const char* prop) {
    GVariant* r = dbus_call(c, ref.bus, ref.path, "org.freedesktop.DBus.Properties", "Get",
                            g_variant_new("(ss)", iface, prop), G_VARIANT_TYPE("(v)"), 2000);
    if (!r) return nullptr;
    GVariant* boxed = g_variant_get_child_value(r, 0);  // type 'v'
    GVariant* inner = g_variant_get_variant(boxed);
    g_variant_unref(boxed);
    g_variant_unref(r);
    return inner;
}

std::string at_prop_string(GDBusConnection* c, const AtspiRef& ref, const char* iface, const char* prop) {
    GVariant* v = dbus_get_prop(c, ref, iface, prop);
    if (!v) return {};
    std::string out;
    if (g_variant_is_of_type(v, G_VARIANT_TYPE_STRING)) out = g_variant_get_string(v, nullptr);
    g_variant_unref(v);
    return out;
}

std::string at_name(GDBusConnection* c, const AtspiRef& ref) {
    return at_prop_string(c, ref, "org.a11y.atspi.Accessible", "Name");
}
std::string at_description(GDBusConnection* c, const AtspiRef& ref) {
    return at_prop_string(c, ref, "org.a11y.atspi.Accessible", "Description");
}

guint32 at_role(GDBusConnection* c, const AtspiRef& ref) {
    GVariant* r = dbus_call(c, ref.bus, ref.path, "org.a11y.atspi.Accessible", "GetRole", nullptr,
                            G_VARIANT_TYPE("(u)"), 2000);
    if (!r) return kRoleSentinel;
    guint32 role = kRoleSentinel;
    g_variant_get(r, "(u)", &role);
    g_variant_unref(r);
    return role;
}

std::vector<uint32_t> at_states(GDBusConnection* c, const AtspiRef& ref) {
    std::vector<uint32_t> out;
    GVariant* r = dbus_call(c, ref.bus, ref.path, "org.a11y.atspi.Accessible", "GetState", nullptr,
                            G_VARIANT_TYPE("(au)"), 2000);
    if (!r) return out;
    GVariant* arr = g_variant_get_child_value(r, 0);
    gsize n = g_variant_n_children(arr);
    out.reserve(n);
    for (gsize i = 0; i < n; ++i) {
        guint32 word = 0;
        g_variant_get_child(arr, i, "u", &word);
        out.push_back(word);
    }
    g_variant_unref(arr);
    g_variant_unref(r);
    return out;
}

bool has_state(const std::vector<uint32_t>& states, guint bit) {
    size_t idx = bit / 32;
    return idx < states.size() && ((states[idx] >> (bit % 32)) & 1u) != 0;
}

std::vector<AtspiRef> at_children(GDBusConnection* c, const AtspiRef& ref) {
    std::vector<AtspiRef> out;
    GVariant* r = dbus_call(c, ref.bus, ref.path, "org.a11y.atspi.Accessible", "GetChildren", nullptr,
                            G_VARIANT_TYPE("(a(so))"), 3000);
    if (!r) return out;
    GVariant* arr = g_variant_get_child_value(r, 0);
    gsize n = g_variant_n_children(arr);
    for (gsize i = 0; i < n; ++i) {
        GVariant* item = g_variant_get_child_value(arr, i);
        const char* bus = nullptr;
        const char* path = nullptr;
        g_variant_get(item, "(&s&o)", &bus, &path);
        if (bus && path && bus[0] && path[0] && std::strcmp(path, "/org/a11y/atspi/null") != 0)
            out.push_back({std::string(bus), std::string(path)});
        g_variant_unref(item);
    }
    g_variant_unref(arr);
    g_variant_unref(r);
    return out;
}

bool at_alive(GDBusConnection* c, const AtspiRef& ref) {
    if (ref.bus.empty() || ref.path.empty()) return false;
    guint32 role = at_role(c, ref);
    if (role == kRoleSentinel) return false;
    return !has_state(at_states(c, ref), kStateDefunct);
}

bool at_do_action(GDBusConnection* c, const AtspiRef& ref) {
    GVariant* r = dbus_call(c, ref.bus, ref.path, "org.a11y.atspi.Action", "DoAction", g_variant_new("(i)", 0),
                            G_VARIANT_TYPE("(b)"), 2000);
    if (!r) return false;
    gboolean ok = FALSE;
    g_variant_get(r, "(b)", &ok);
    g_variant_unref(r);
    return ok != FALSE;
}

bool at_grab_focus(GDBusConnection* c, const AtspiRef& ref) {
    GVariant* r = dbus_call(c, ref.bus, ref.path, "org.a11y.atspi.Component", "GrabFocus", nullptr,
                            G_VARIANT_TYPE("(b)"), 1500);
    if (!r) return false;
    gboolean ok = FALSE;
    g_variant_get(r, "(b)", &ok);
    g_variant_unref(r);
    return ok != FALSE;
}

bool at_extents(GDBusConnection* c, const AtspiRef& ref, int* x, int* y, int* w, int* h) {
    GVariant* r = dbus_call(c, ref.bus, ref.path, "org.a11y.atspi.Component", "GetExtents",
                            g_variant_new("(u)", (guint32)0), G_VARIANT_TYPE("((iiii))"), 1500);
    if (!r) return false;
    gint32 a = 0, b = 0, cw = 0, d = 0;
    g_variant_get(r, "((iiii))", &a, &b, &cw, &d);
    g_variant_unref(r);
    *x = a;
    *y = b;
    *w = cw;
    *h = d;
    return true;
}

std::string at_text_all(GDBusConnection* c, const AtspiRef& ref, int max_chars) {
    if (!c || ref.path.empty()) return {};
    int count = -1;
    GVariant* prop = dbus_get_prop(c, ref, "org.a11y.atspi.Text", "CharacterCount");
    if (prop) {
        if (g_variant_is_of_type(prop, G_VARIANT_TYPE_INT32)) count = g_variant_get_int32(prop);
        g_variant_unref(prop);
    }
    if (count == 0) return {};
    int end = count > 0 ? count : -1;  // -1 means "to the end"
    if (max_chars > 0 && (end < 0 || end > max_chars)) end = max_chars;
    GVariant* r = dbus_call(c, ref.bus, ref.path, "org.a11y.atspi.Text", "GetText", g_variant_new("(ii)", 0, end),
                            G_VARIANT_TYPE("(s)"), 3000);
    if (!r) return {};
    const char* s = nullptr;
    g_variant_get(r, "(&s)", &s);
    std::string out = s ? s : "";
    g_variant_unref(r);
    return out;
}

bool at_editable_set(GDBusConnection* c, const AtspiRef& ref, const std::string& text) {
    GVariant* r = dbus_call(c, ref.bus, ref.path, "org.a11y.atspi.EditableText", "SetTextContents",
                            g_variant_new("(s)", text.c_str()), G_VARIANT_TYPE("(b)"), 2500);
    if (!r) return false;
    gboolean ok = FALSE;
    g_variant_get(r, "(b)", &ok);
    g_variant_unref(r);
    return ok != FALSE;
}

bool at_editable_insert(GDBusConnection* c, const AtspiRef& ref, const std::string& existing,
                        const std::string& text) {
    int pos = (int)g_utf8_strlen(existing.c_str(), -1);
    GVariant* r = dbus_call(c, ref.bus, ref.path, "org.a11y.atspi.EditableText", "InsertText",
                            g_variant_new("(isi)", pos, text.c_str(), (int)text.size()), G_VARIANT_TYPE("(b)"), 2500);
    if (!r) return false;
    gboolean ok = FALSE;
    g_variant_get(r, "(b)", &ok);
    g_variant_unref(r);
    return ok != FALSE;
}

// ---- window discovery ---------------------------------------------------------------------------------------------
std::string make_token(const AtspiRef& app, const AtspiRef& frame) { return app.bus + "\n" + frame.path; }
AtspiRef frame_from_token(const std::string& token) {
    size_t p = token.find('\n');
    if (p == std::string::npos) return {};
    return {token.substr(0, p), token.substr(p + 1)};
}

struct LinuxWindow {
    AtspiRef app, frame;
    std::string app_name, title;
    bool active = false;
    std::string token;
};

bool find_browser_window(GDBusConnection* c, LinuxWindow* out, std::string* err) {
    AtspiRef root{"org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root"};
    std::vector<AtspiRef> apps = at_children(c, root);
    if (apps.empty()) {
        *err = "AT-SPI accessibility is not available (no applications are registered on the accessibility bus). "
               "Enable accessibility in your desktop settings and restart the browser.";
        return false;
    }
    LinuxWindow fallback;
    bool have_fallback = false;
    for (auto& app : apps) {
        std::string nm = at_name(c, app);
        if (!is_browser_app_name(nm)) continue;
        for (auto& frame : at_children(c, app)) {
            guint32 role = at_role(c, frame);
            if (role != kRoleFrame && role != kRoleDialog && role != kRoleWindow) continue;
            std::vector<uint32_t> st = at_states(c, frame);
            if (has_state(st, kStateDefunct)) continue;
            if (!has_state(st, kStateShowing) && !has_state(st, kStateVisible)) continue;
            LinuxWindow w;
            w.app = app;
            w.frame = frame;
            w.app_name = nm;
            w.title = at_name(c, frame);
            w.token = make_token(app, frame);
            w.active = has_state(st, kStateActive);
            if (w.active) {
                *out = w;
                return true;
            }
            if (!have_fallback) {
                fallback = w;
                have_fallback = true;
            }
        }
    }
    if (have_fallback) {
        *out = fallback;
        return true;
    }
    *err = kErrNoBrowser;
    return false;
}

// Token of the browser window that is currently active ("" when a non-browser app is in front, or the toolkit does
// not expose STATE_ACTIVE on frames). Used for the "different browser window is in front" guard.
std::string front_browser_token(GDBusConnection* c) {
    if (!c) return {};
    AtspiRef root{"org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root"};
    for (auto& app : at_children(c, root)) {
        if (!is_browser_app_name(at_name(c, app))) continue;
        for (auto& frame : at_children(c, app)) {
            std::vector<uint32_t> st = at_states(c, frame);
            if (has_state(st, kStateDefunct)) continue;
            if (has_state(st, kStateActive)) return make_token(app, frame);
        }
    }
    return {};
}

// ---- coordinate input fallbacks (X11 XTest, then xdotool) ---------------------------------------------------------
#if defined(VC_HAVE_X11) && defined(VC_HAVE_XTEST)
bool xtest_click(int cx, int cy) {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return false;
    XTestFakeMotionEvent(dpy, -1, cx, cy, 0);
    XFlush(dpy);
    usleep(40 * 1000);
    XTestFakeButtonEvent(dpy, 1, True, 0);
    XTestFakeButtonEvent(dpy, 1, False, 0);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return true;
}
#else
bool xtest_click(int, int) { return false; }
#endif

bool xdotool_click(int cx, int cy) {
    if (!command_on_path("xdotool")) return false;
    auto r = run({"xdotool", "mousemove", "--sync", std::to_string(cx), std::to_string(cy), "click", "1"});
    return r.ok();
}

void bring_frame_to_front(GDBusConnection* c, const AtspiRef& frame) {
    if (frame.path.empty()) return;
    std::vector<uint32_t> st = at_states(c, frame);
    if (has_state(st, kStateActive)) return;
    at_grab_focus(c, frame);
    if (current_session() == Session::WaylandDesktop) return;  // wmctrl / xdotool only drive X11 / XWayland windows
    std::string title = at_name(c, frame);
    if (title.empty()) return;
    if (command_on_path("wmctrl")) {
        auto r = run({"wmctrl", "-lp"});
        if (r.ok()) {
            for (auto& e : parse_wmctrl_lp(r.output)) {
                if (e.title == title && !e.id.empty()) {
                    run({"wmctrl", "-i", "-a", e.id});
                    usleep(250 * 1000);
                    return;
                }
            }
        }
    }
    if (command_on_path("xdotool")) {
        run({"xdotool", "search", "--onlyvisible", "--name", title, "windowactivate", "--sync"});
        usleep(250 * 1000);
    }
}

// ---- keyboard injection --------------------------------------------------------------------------------------------
class InputInjector {
public:
    InputInjector() = default;
    ~InputInjector() { close(); }
    InputInjector(const InputInjector&) = delete;
    InputInjector& operator=(const InputInjector&) = delete;

    bool open() {
        bool wayland = current_session() == Session::WaylandDesktop;
        have_xdotool_ = command_on_path("xdotool");
#if defined(VC_HAVE_X11) && defined(VC_HAVE_XTEST)
        if (!wayland) {
            dpy_ = XOpenDisplay(nullptr);
            have_xtest_ = dpy_ != nullptr;
        }
#else
        (void)wayland;
#endif
        ready_ = have_xtest_ || have_xdotool_;
        return ready_;
    }
    void close() {
#if defined(VC_HAVE_X11) && defined(VC_HAVE_XTEST)
        if (dpy_) {
            XCloseDisplay(dpy_);
            dpy_ = nullptr;
        }
#endif
        have_xtest_ = false;
    }
    bool ready() const { return ready_; }
    bool key_action(KeyAction a);
    bool type_text(const std::string& text);

private:
#if defined(VC_HAVE_X11) && defined(VC_HAVE_XTEST)
    bool xtest_key_action(KeyAction a);
    bool xtest_type_text(const std::string& text);
    Display* dpy_ = nullptr;
#endif
    bool have_xtest_ = false;
    bool have_xdotool_ = false;
    bool ready_ = false;
};

bool InputInjector::key_action(KeyAction a) {
    const char* spec = "Return";
    switch (a) {
        case KeyAction::SelectAll: spec = "ctrl+a"; break;
        case KeyAction::AddressBar: spec = "ctrl+l"; break;
        case KeyAction::NewTab: spec = "ctrl+t"; break;
        case KeyAction::CloseTab: spec = "ctrl+w"; break;
        case KeyAction::Enter: spec = "Return"; break;
    }
#if defined(VC_HAVE_X11) && defined(VC_HAVE_XTEST)
    if (have_xtest_ && dpy_ && xtest_key_action(a)) return true;
#endif
    if (have_xdotool_) {
        auto r = run({"xdotool", "key", "--clearmodifiers", spec});
        if (r.ok()) return true;
    }
    return false;
}

#if defined(VC_HAVE_X11) && defined(VC_HAVE_XTEST)
bool InputInjector::xtest_key_action(KeyAction a) {
    if (a == KeyAction::Enter) {
        KeyCode kc = XKeysymToKeycode(dpy_, XK_Return);
        if (!kc) return false;
        XTestFakeKeyEvent(dpy_, kc, True, 0);
        XTestFakeKeyEvent(dpy_, kc, False, 0);
        XFlush(dpy_);
        return true;
    }
    KeySym letter = 0;
    switch (a) {
        case KeyAction::SelectAll: letter = XK_a; break;
        case KeyAction::AddressBar: letter = XK_l; break;
        case KeyAction::NewTab: letter = XK_t; break;
        case KeyAction::CloseTab: letter = XK_w; break;
        default: return false;
    }
    KeyCode ctrl = XKeysymToKeycode(dpy_, XK_Control_L);
    KeyCode kc = XKeysymToKeycode(dpy_, letter);
    if (!ctrl || !kc) return false;
    XTestFakeKeyEvent(dpy_, ctrl, True, 0);
    XTestFakeKeyEvent(dpy_, kc, True, 0);
    XTestFakeKeyEvent(dpy_, kc, False, 0);
    XTestFakeKeyEvent(dpy_, ctrl, False, 0);
    XFlush(dpy_);
    return true;
}

bool InputInjector::xtest_type_text(const std::string& text) {
    for (unsigned char ch : text) {
        if (ch == '\r') continue;
        if (ch == '\n' || ch == '\t') {
            KeySym ks = ch == '\n' ? XK_Return : XK_Tab;
            KeyCode kc = XKeysymToKeycode(dpy_, ks);
            if (!kc) return false;
            XTestFakeKeyEvent(dpy_, kc, True, 0);
            XTestFakeKeyEvent(dpy_, kc, False, 0);
            XFlush(dpy_);
            usleep(10 * 1000);
            continue;
        }
        if (ch < 0x20 || ch > 0x7E) return false;  // non-ASCII goes through xdotool
        KeySym ks = (KeySym)ch;  // ASCII keysyms equal their code point
        KeyCode kc = XKeysymToKeycode(dpy_, ks);
        if (!kc) return false;
        KeySym lo = XkbKeycodeToKeysym(dpy_, kc, 0, 0);
        KeySym hi = XkbKeycodeToKeysym(dpy_, kc, 0, 1);
        KeyCode shift = (hi == ks && lo != ks) ? XKeysymToKeycode(dpy_, XK_Shift_L) : 0;
        if (shift) XTestFakeKeyEvent(dpy_, shift, True, 0);
        XTestFakeKeyEvent(dpy_, kc, True, 0);
        XTestFakeKeyEvent(dpy_, kc, False, 0);
        if (shift) XTestFakeKeyEvent(dpy_, shift, False, 0);
        XFlush(dpy_);
        usleep(8 * 1000);
    }
    return true;
}
#endif

bool InputInjector::type_text(const std::string& text) {
    bool ascii = true;
    for (unsigned char ch : text)
        if (ch >= 0x80) {
            ascii = false;
            break;
        }
#if defined(VC_HAVE_X11) && defined(VC_HAVE_XTEST)
    if (ascii && have_xtest_ && dpy_ && xtest_type_text(text)) return true;
#else
    (void)ascii;
#endif
    if (have_xdotool_) {
        auto r = run({"xdotool", "type", "--clearmodifiers", "--delay", "8", "--", text}, {}, 30000);
        if (r.ok()) return true;
    }
    return false;
}

// ---- element traversal -------------------------------------------------------------------------------------------
struct LinuxCollector {
    GDBusConnection* c = nullptr;
    size_t max = 60;
    bool include_tabs = false;
    bool stop = false;
    std::vector<AtspiRef> refs;
    std::vector<ElementInfo> info;
    std::vector<std::string> seen;
    int visited = 0;
};

void collect_linux(LinuxCollector& col, const AtspiRef& ref, int depth) {
    if (col.stop || depth > 40 || col.visited > 2500 || col.info.size() >= col.max) return;
    ++col.visited;
    guint32 role = at_role(col.c, ref);
    if (role == kRoleSentinel) return;
    std::vector<uint32_t> st = at_states(col.c, ref);
    if (has_state(st, kStateDefunct)) return;
    if (!has_state(st, kStateShowing) && !has_state(st, kStateVisible)) return;
    const char* mapped = linux_role_for(role);
    if (mapped && *mapped && (col.include_tabs || std::strcmp(mapped, "tab") != 0)) {
        std::string name = trim(at_name(col.c, ref));
        if (name.empty()) name = trim(at_description(col.c, ref));
        int x = 0, y = 0, w = 0, h = 0;
        bool has_ext = at_extents(col.c, ref, &x, &y, &w, &h);
        ElementInfo info;
        if (accept_element(col.seen, mapped, name, x, y, w, h, has_ext, linux_role_is_password(role), &info)) {
            col.info.push_back(info);
            col.refs.push_back(ref);
            if (col.info.size() >= col.max) {
                col.stop = true;
                return;
            }
        }
    }
    for (auto& k : at_children(col.c, ref)) {
        collect_linux(col, k, depth + 1);
        if (col.stop) return;
    }
}

bool find_document_ref(GDBusConnection* c, const AtspiRef& el, AtspiRef* out, int depth, int* visited) {
    if (depth > 40 || *visited > 3000) return false;
    ++*visited;
    guint32 role = at_role(c, el);
    if (role == kRoleSentinel) return false;
    if (role == kRoleDocWeb || role == kRoleDocFrame) {
        *out = el;
        return true;
    }
    if (has_state(at_states(c, el), kStateDefunct)) return false;
    for (auto& k : at_children(c, el))
        if (find_document_ref(c, k, out, depth + 1, visited)) return true;
    return false;
}

std::string find_address_url(GDBusConnection* c, const AtspiRef& el, int depth, int* visited, int* checked) {
    if (depth > 30 || *visited > 3000 || *checked >= 40) return {};
    ++*visited;
    guint32 role = at_role(c, el);
    if (role == kRoleSentinel) return {};
    if (role == kRoleEntry || role == kRolePassText || role == kRoleCombo) {
        ++*checked;
        std::string names = at_name(c, el) + " " + at_description(c, el);
        if (is_address_field_name(names)) {
            std::string v = trim(at_text_all(c, el, 400));
            if (!v.empty()) return v;
        }
    }
    for (auto& k : at_children(c, el)) {
        std::string r = find_address_url(c, k, depth + 1, visited, checked);
        if (!r.empty()) return r;
    }
    return {};
}

void collect_tabs_linux(GDBusConnection* c, const AtspiRef& el, int depth, int* visited, std::vector<AtspiRef>& refs,
                        std::vector<TabInfo>& tabs) {
    if (depth > 40 || *visited > 2500 || tabs.size() >= 40) return;
    ++*visited;
    guint32 role = at_role(c, el);
    if (role == kRoleSentinel) return;
    std::vector<uint32_t> st = at_states(c, el);
    if (has_state(st, kStateDefunct)) return;
    if (role == kRolePageTab) {
        std::string name = trim(at_name(c, el));
        if (!name.empty()) {
            tabs.push_back({name, has_state(st, kStateSelected)});
            refs.push_back(el);
            if (tabs.size() >= 40) return;
        }
    }
    for (auto& k : at_children(c, el)) {
        collect_tabs_linux(c, k, depth + 1, visited, refs, tabs);
        if (tabs.size() >= 40) return;
    }
}

void collect_text_linux(GDBusConnection* c, const AtspiRef& el, int depth, int* visited, std::string& out,
                        size_t max) {
    if (depth > 40 || *visited > 4000 || out.size() >= max) return;
    ++*visited;
    guint32 role = at_role(c, el);
    if (role == kRoleSentinel) return;
    std::vector<uint32_t> st = at_states(c, el);
    if (has_state(st, kStateDefunct)) return;
    if (has_state(st, kStateShowing) || has_state(st, kStateVisible)) {
        if (role == kRoleStatic || role == kRoleHeading || role == kRoleLabel || role == kRoleParagraph) {
            std::string name = trim(at_name(c, el));
            if (!name.empty()) {
                out += name;
                out += "\n";
                if (out.size() >= max) return;
            }
        } else if (role == kRoleText) {
            std::string txt = trim(at_text_all(c, el, (int)std::min<size_t>(max, 4000)));
            if (!txt.empty()) {
                out += txt;
                out += "\n";
                if (out.size() >= max) return;
            }
        }
    }
    for (auto& k : at_children(c, el)) {
        collect_text_linux(c, k, depth + 1, visited, out, max);
        if (out.size() >= max) return;
    }
}

enum class ActivateOutcome { Ok, Failed, WaylandNoCoords };

bool coordinate_click(int x, int y, int w, int h) {
    if (w < 2 || h < 2) return false;
    int cx = x + w / 2, cy = y + h / 2;
    if (xtest_click(cx, cy)) return true;
    return xdotool_click(cx, cy);
}

ActivateOutcome activate_linux(GDBusConnection* c, const AtspiRef& ref, const std::string& token, int x, int y,
                               int w, int h, bool has_ext) {
    if (at_do_action(c, ref)) return ActivateOutcome::Ok;
    if (!has_ext || w < 2 || h < 2) return ActivateOutcome::Failed;
    if (current_session() == Session::WaylandDesktop) return ActivateOutcome::WaylandNoCoords;
    AtspiRef frame = frame_from_token(token);
    if (!frame.path.empty()) bring_frame_to_front(c, frame);
    usleep(80 * 1000);
    return coordinate_click(x, y, w, h) ? ActivateOutcome::Ok : ActivateOutcome::Failed;
}

void ensure_snapshot_for_text(const json& a) {
    if (!wants_auto_snapshot(a)) return;
    if (!cache().empty()) return;
    browser_snapshot_impl(json::object());
}

}  // namespace

// ---- tools -------------------------------------------------------------------------------------------------------

std::string browser_snapshot_impl(const json& a) {
    std::string err;
    Bus bus;
    if (!open_bus(&bus, &err)) return "Error: " + err;
    LinuxWindow win;
    if (!find_browser_window(bus.a11y, &win, &err)) return "Error: " + err;

    bool whole = arg_string(a, {"scope"}, "page") == "browser";
    size_t max = (size_t)arg_int_clamped(a, "max", 60, 5, 150);

    LinuxCollector col;
    col.c = bus.a11y;
    col.max = max;
    col.include_tabs = whole;
    bool page_scoped = false;
    for (int attempt = 0; attempt < 4 && col.info.empty(); ++attempt) {
        if (attempt) usleep(700 * 1000);  // browsers build their accessibility tree lazily on the first request
        AtspiRef root = win.frame;
        if (!whole) {
            AtspiRef doc;
            int visited = 0;
            bool found = find_document_ref(bus.a11y, win.frame, &doc, 0, &visited);
            if (!found && attempt < 3) continue;
            if (found) {
                root = doc;
                page_scoped = true;
            }
        }
        col.stop = false;
        col.visited = 0;
        col.refs.clear();
        col.info.clear();
        col.seen.clear();
        collect_linux(col, root, 0);
    }
    {
        std::lock_guard<std::mutex> lk(cache().mu);
        cache().window_token = win.token;
        cache().refs = col.refs;
        cache().info = col.info;
    }
    std::string title = trim(at_name(bus.a11y, win.frame));
    int visited = 0, checked = 0;
    std::string url = trim(find_address_url(bus.a11y, win.frame, 0, &visited, &checked));
    return format_snapshot(title, url, col.info, whole, page_scoped);
}

std::string browser_click_impl(const json& a) {
    ensure_snapshot_for_text(a);
    std::string err;
    Bus bus;
    if (!open_bus(&bus, &err)) return "Error: " + err;
    AtspiRef el;
    std::string role, name, note, token;
    int x = 0, y = 0, w = 0, h = 0;
    bool has_ext = false;
    {
        std::lock_guard<std::mutex> lk(cache().mu);
        ResolveResult rr = resolve_element(cache().info, a);
        if (!rr.ok) return "Error: " + rr.error;
        std::string guard = window_guard_error(cache().window_token, front_browser_token(bus.a11y));
        if (!guard.empty()) return "Error: " + guard;
        el = cache().refs[rr.index];
        role = cache().info[rr.index].role;
        name = cache().info[rr.index].name;
        note = rr.note;
        x = cache().info[rr.index].x;
        y = cache().info[rr.index].y;
        w = cache().info[rr.index].w;
        h = cache().info[rr.index].h;
        has_ext = w > 0 || h > 0;
        token = cache().window_token;
        if (!at_alive(bus.a11y, el)) return "Error: " + std::string(kErrElementGone);
    }
    ActivateOutcome r = activate_linux(bus.a11y, el, token, x, y, w, h, has_ext);
    if (r == ActivateOutcome::WaylandNoCoords)
        return "Error: could not click " + element_label(role, name) +
               " (it has no accessibility action, and coordinate clicks do not work on Wayland)";
    if (r != ActivateOutcome::Ok) return "Error: could not click " + element_label(role, name);
    usleep(450 * 1000);
    return click_result(role, name, note);
}

std::string browser_type_impl(const json& a) {
    TypeArgs t = parse_type_args(a);
    if (!t.error.empty()) return "Error: " + t.error;
    std::string err;
    Bus bus;
    if (!open_bus(&bus, &err)) return "Error: " + err;

    std::string what = "the focused field";
    AtspiRef target;
    bool has_target = false;
    int x = 0, y = 0, w = 0, h = 0;
    bool has_ext = false;
    if (t.has_target) {
        ensure_snapshot_for_text(a);
        std::string role, name, note, token;
        {
            std::lock_guard<std::mutex> lk(cache().mu);
            ResolveResult rr = resolve_element(cache().info, a);
            if (!rr.ok) return "Error: " + rr.error;
            std::string guard = window_guard_error(cache().window_token, front_browser_token(bus.a11y));
            if (!guard.empty()) return "Error: " + guard;
            AtspiRef el = cache().refs[rr.index];
            role = cache().info[rr.index].role;
            name = cache().info[rr.index].name;
            note = rr.note;
            if (cache().info[rr.index].password) return "Error: " + std::string(kErrPassword);
            if (!at_alive(bus.a11y, el)) return "Error: " + std::string(kErrElementGone);
            x = cache().info[rr.index].x;
            y = cache().info[rr.index].y;
            w = cache().info[rr.index].w;
            h = cache().info[rr.index].h;
            has_ext = w > 0 || h > 0;
            token = cache().window_token;
            target = el;
            has_target = true;
            what = element_label(role, name) + note;
        }
        AtspiRef frame = frame_from_token(token);
        if (!frame.path.empty()) bring_frame_to_front(bus.a11y, frame);
        bool focused = at_grab_focus(bus.a11y, target);
        if (!focused && has_ext && w >= 2 && h >= 2 && current_session() != Session::WaylandDesktop) {
            usleep(80 * 1000);
            coordinate_click(x, y, w, h);
        }
        usleep(120 * 1000);
    }

    InputInjector inj;
    bool typed = false;
    if (inj.open()) {
        if (t.clear) {
            inj.key_action(KeyAction::SelectAll);
            usleep(40 * 1000);
        }
        typed = inj.type_text(t.text);
    }
    if (!typed) {
        // Accessibility fallback for text boxes: works on Wayland where key injection is unavailable.
        if (has_target) {
            if (t.clear) {
                typed = at_editable_set(bus.a11y, target, t.text);
            } else {
                std::string existing = at_text_all(bus.a11y, target, 2000);
                typed = at_editable_insert(bus.a11y, target, existing, t.text);
            }
        }
        if (!typed)
            return "Error: cannot type: keyboard input is not available (Wayland session or no X11/XTest/xdotool).";
        if (t.submit)
            return "Error: typed " + std::to_string(t.text.size()) + " characters into " + what +
                   " but could not press Enter (keyboard input is not available on Wayland).";
        return type_result(t.text.size(), what, false);
    }
    if (t.submit) {
        usleep(80 * 1000);
        if (!inj.key_action(KeyAction::Enter))
            return "Error: typed " + std::to_string(t.text.size()) + " characters into " + what +
                   " but could not press Enter.";
        usleep(500 * 1000);
    }
    return type_result(t.text.size(), what, t.submit);
}

std::string browser_navigate_impl(const json& a) {
    std::string err;
    std::string url = normalize_navigate_url(arg_string(a, {"url"}, ""), &err);
    if (url.empty()) return "Error: " + err;
    Bus bus;
    if (!open_bus(&bus, &err)) return "Error: " + err;
    LinuxWindow win;
    if (!find_browser_window(bus.a11y, &win, &err)) return "Error: " + err;
    bring_frame_to_front(bus.a11y, win.frame);
    usleep(150 * 1000);
    InputInjector inj;
    if (!inj.open())
        return "Error: cannot navigate: keyboard input is not available (Wayland session or no X11/XTest/xdotool).";
    if (!inj.key_action(KeyAction::AddressBar))
        return "Error: cannot navigate: keyboard input is not available.";
    usleep(150 * 1000);
    if (!inj.key_action(KeyAction::SelectAll))
        return "Error: cannot navigate: keyboard input is not available.";
    if (!inj.type_text(url)) return "Error: cannot navigate: could not type the address.";
    usleep(80 * 1000);
    if (!inj.key_action(KeyAction::Enter))
        return "Error: cannot navigate: keyboard input is not available.";
    usleep(1500 * 1000);
    cache().clear();  // the old page's elements are no longer valid
    return navigate_result(url);
}

std::string browser_get_text_impl(const json& a) {
    std::string err;
    Bus bus;
    if (!open_bus(&bus, &err)) return "Error: " + err;
    LinuxWindow win;
    if (!find_browser_window(bus.a11y, &win, &err)) return "Error: " + err;
    int max_chars = arg_int_clamped(a, "max_chars", 3000, 200, 10000);
    AtspiRef doc;
    int visited = 0;
    if (!find_document_ref(bus.a11y, win.frame, &doc, 0, &visited)) return "Error: no page content found.";
    std::string text = trim(at_text_all(bus.a11y, doc, max_chars));
    if (text.empty()) {
        std::string collected;
        int tvisited = 0;
        collect_text_linux(bus.a11y, doc, 0, &tvisited, collected, (size_t)max_chars);
        text = trim(collected);
    }
    if (text.empty()) return "The page has no readable text yet (it may still be loading).";
    return clip_text(text, (size_t)max_chars);
}

std::string browser_tabs_impl(const json& a) {
    std::string action = arg_string(a, {"action"}, "list");
    std::string err;
    Bus bus;
    if (!open_bus(&bus, &err)) return "Error: " + err;
    LinuxWindow win;
    if (!find_browser_window(bus.a11y, &win, &err)) return "Error: " + err;
    if (action == "new" || action == "close") {
        bring_frame_to_front(bus.a11y, win.frame);
        usleep(40 * 1000);
        InputInjector inj;
        bool ok = inj.open() && inj.key_action(action == "new" ? KeyAction::NewTab : KeyAction::CloseTab);
        if (!ok)
            return std::string("Error: cannot ") + (action == "new" ? "open a new tab" : "close the tab") +
                   ": keyboard input is not available (Wayland session or no X11/XTest/xdotool).";
        usleep((action == "new" ? 400 : 300) * 1000);
        return action == "new" ? "Opened a new tab." : "Closed the current tab.";
    }

    std::vector<AtspiRef> refs;
    std::vector<TabInfo> tabs;
    int visited = 0;
    collect_tabs_linux(bus.a11y, win.frame, 0, &visited, refs, tabs);
    if (tabs.empty()) return "No tabs found.";
    std::string out = format_tab_lines(tabs);
    if (action == "list") return "Tabs:\n" + out;
    if (action == "switch") {
        int pick = pick_tab(tabs, a);
        if (pick < 0 || pick >= (int)tabs.size()) return "Error: no matching tab. Tabs:\n" + out;
        bool ok = at_do_action(bus.a11y, refs[pick]);
        if (!ok) {
            int x = 0, y = 0, w = 0, h = 0;
            if (at_extents(bus.a11y, refs[pick], &x, &y, &w, &h) && w >= 2 && h >= 2 &&
                current_session() != Session::WaylandDesktop) {
                bring_frame_to_front(bus.a11y, win.frame);
                usleep(80 * 1000);
                ok = coordinate_click(x, y, w, h);
            }
        }
        if (!ok) return "Error: could not switch to that tab.";
        usleep(300 * 1000);
        cache().clear();
        return "Switched to tab \"" + clip_text(tabs[pick].name, 80) + "\".";
    }
    return "Error: unknown action '" + action + "'.";
}

#else  // !VC_HAVE_GIO

namespace {
constexpr const char* kNoAtspi =
    "Error: AT-SPI accessibility is not available (VoiceController was built without GLib/GIO).";
}

std::string browser_snapshot_impl(const json&) { return kNoAtspi; }
std::string browser_click_impl(const json&) { return kNoAtspi; }
std::string browser_type_impl(const json&) { return kNoAtspi; }
std::string browser_navigate_impl(const json&) { return kNoAtspi; }
std::string browser_get_text_impl(const json&) { return kNoAtspi; }
std::string browser_tabs_impl(const json&) { return kNoAtspi; }

#endif  // VC_HAVE_GIO

}  // namespace vc::tools::browser
