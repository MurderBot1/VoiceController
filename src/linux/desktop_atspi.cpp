#include "linux/desktop_atspi.h"

#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>

#include "util.h"

#ifdef VC_HAVE_GIO
#include <gio/gio.h>
#endif

namespace vc::desk::atspi {

// AtspiRole values.
std::string role_for(unsigned role, bool editable, bool multi_line, const std::string& process) {
    const std::string text = multi_line && is_editor_process(process) ? "document" : "textbox";
    switch (role) {
        case 7: return "checkbox";
        case 8: case 33: case 35: case 45: return "menuitem";
        case 10: case 57: return "headeritem";
        case 11: case 76: return "dropdown";
        case 32: return "item";
        case 37: return "tab";
        case 40: case 79: return "textbox";  // password text, entry
        case 43: case 62: return "button";
        case 44: return "radio";
        case 51: return "slider";
        case 52: return "spinner";
        case 56: case 90: return "row";
        case 60: return "textbox";  // terminal
        case 61: return editable ? text : "element";
        case 82: case 94: case 95: return editable ? "document" : "element";
        case 88: return "link";
        case 91: return "treeitem";
        default: return "element";
    }
}

#ifdef VC_HAVE_GIO
namespace {

enum State { kActive = 1, kChecked = 4, kCollapsed = 5, kDefunct = 6, kEditable = 7, kEnabled = 8, kExpandable = 9,
             kExpanded = 10, kFocused = 12, kModal = 16, kMultiLine = 17, kSelected = 23, kSensitive = 24, kShowing = 25 };
constexpr guint32 kDialog = 16, kFileChooser = 19, kFrame = 23, kPassword = 40, kTerminal = 60, kWindow = 69, kAlert = 2;
constexpr const char* kAcc = "org.a11y.atspi.Accessible";

std::mutex g_mu;
GDBusConnection* g_a11y = nullptr;

GVariant* call_on(GDBusConnection* c, const std::string& dest, const std::string& path, const char* iface, const char* method,
                  GVariant* params, const char* reply, int timeout_ms = 2000) {
    if (!c) {
        if (params) g_variant_unref(g_variant_ref_sink(params));
        return nullptr;
    }
    return g_dbus_connection_call_sync(c, dest.c_str(), path.c_str(), iface, method, params, G_VARIANT_TYPE(reply),
                                       G_DBUS_CALL_FLAGS_NONE, timeout_ms, nullptr, nullptr);
}

GDBusConnection* bus(std::string* err) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_a11y && !g_dbus_connection_is_closed(g_a11y)) return g_a11y;
    if (g_a11y) g_object_unref(g_a11y);
    g_a11y = nullptr;
    const char* why = "accessibility is not available (no session D-Bus).";
    if (GDBusConnection* session = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr)) {
        // Asks GNOME / GTK / Qt / Chromium to build their accessibility trees.
        GVariant* on = call_on(session, "org.a11y.Bus", "/org/a11y/bus", "org.freedesktop.DBus.Properties", "Set",
                               g_variant_new("(ssv)", "org.a11y.Status", "IsEnabled", g_variant_new_boolean(TRUE)), "()");
        if (on) g_variant_unref(on);
        why = "AT-SPI accessibility is not available. Enable accessibility in your desktop settings and restart the app.";
        if (GVariant* r = call_on(session, "org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress", nullptr, "(s)")) {
            const char* address = nullptr;
            g_variant_get(r, "(&s)", &address);
            if (address && *address)
                g_a11y = g_dbus_connection_new_for_address_sync(
                    address,
                    (GDBusConnectionFlags)(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                           G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
                    nullptr, nullptr, nullptr);
            g_variant_unref(r);
        }
        g_object_unref(session);
    }
    if (!g_a11y && err) *err = why;
    return g_a11y;
}

GVariant* call(const Ref& r, const char* iface, const char* method, GVariant* params, const char* reply) {
    return call_on(bus(nullptr), r.bus, r.path, iface, method, params, reply);
}

GVariant* prop(const Ref& r, const char* iface, const char* name) {
    GVariant* reply = call(r, "org.freedesktop.DBus.Properties", "Get", g_variant_new("(ss)", iface, name), "(v)");
    if (!reply) return nullptr;
    GVariant* v = nullptr;
    g_variant_get(reply, "(v)", &v);
    g_variant_unref(reply);
    return v;
}

std::string prop_string(const Ref& r, const char* name) {
    std::string out;
    if (GVariant* v = prop(r, kAcc, name)) {
        if (g_variant_is_of_type(v, G_VARIANT_TYPE_STRING)) out = g_variant_get_string(v, nullptr);
        g_variant_unref(v);
    }
    return out;
}

guint32 role_of(const Ref& r) {
    guint32 role = 0xFFFFFFFFu;
    if (GVariant* v = call(r, kAcc, "GetRole", nullptr, "(u)")) {
        g_variant_get(v, "(u)", &role);
        g_variant_unref(v);
    }
    return role;
}

std::uint64_t states_of(const Ref& r) {
    std::uint64_t bits = 0;
    if (GVariant* v = call(r, kAcc, "GetState", nullptr, "(au)")) {
        GVariant* arr = g_variant_get_child_value(v, 0);
        for (gsize i = 0; i < g_variant_n_children(arr) && i < 2; ++i) {
            guint32 word = 0;
            g_variant_get_child(arr, i, "u", &word);
            bits |= (std::uint64_t)word << (32 * i);
        }
        g_variant_unref(arr);
        g_variant_unref(v);
    }
    return bits;
}
bool has(std::uint64_t states, int bit) { return (states >> bit) & 1u; }

std::vector<Ref> children(const Ref& r) {
    std::vector<Ref> out;
    GVariant* v = call(r, kAcc, "GetChildren", nullptr, "(a(so))");
    if (!v) return out;
    GVariant* arr = g_variant_get_child_value(v, 0);
    for (gsize i = 0; i < g_variant_n_children(arr) && i < 500; ++i) {
        const char* name = nullptr;
        const char* path = nullptr;
        g_variant_get_child(arr, i, "(&s&o)", &name, &path);
        if (name && path && *name && std::strcmp(path, "/org/a11y/atspi/null") != 0) out.push_back({name, path});
    }
    g_variant_unref(arr);
    g_variant_unref(v);
    return out;
}

bool extents(const Ref& r, Box* b) {
    GVariant* v = call(r, "org.a11y.atspi.Component", "GetExtents", g_variant_new("(u)", (guint32)0 /* screen */), "((iiii))");
    if (!v) return false;
    gint32 x = 0, y = 0, w = 0, h = 0;
    g_variant_get(v, "((iiii))", &x, &y, &w, &h);
    g_variant_unref(v);
    *b = {x, y, w, h};
    return w > 0 && h > 0;
}

std::string text_of(const Ref& r, int max) {
    GVariant* count = prop(r, "org.a11y.atspi.Text", "CharacterCount");
    if (!count) return {};
    int n = g_variant_is_of_type(count, G_VARIANT_TYPE_INT32) ? g_variant_get_int32(count) : 0;
    g_variant_unref(count);
    if (n <= 0) return {};
    std::string out;
    if (GVariant* v = call(r, "org.a11y.atspi.Text", "GetText", g_variant_new("(ii)", 0, std::min(n, max)), "(s)")) {
        const char* s = nullptr;
        g_variant_get(v, "(&s)", &s);
        if (s) out = s;
        g_variant_unref(v);
    }
    return out;
}

std::string placeholder(const Ref& r) {
    std::string out;
    if (GVariant* v = call(r, kAcc, "GetAttributes", nullptr, "(a{ss})")) {
        GVariant* dict = g_variant_get_child_value(v, 0);
        const char* s = nullptr;
        if (g_variant_lookup(dict, "placeholder-text", "&s", &s) && s) out = s;
        g_variant_unref(dict);
        g_variant_unref(v);
    }
    return out;
}

const Ref* ref_of(const Element& e) { return static_cast<const Ref*>(e.native.get()); }

std::string process_of(const Ref& r) {
    int pid = 0;
    if (GVariant* v = call_on(bus(nullptr), "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                              "GetConnectionUnixProcessID", g_variant_new("(s)", r.bus.c_str()), "(u)")) {
        guint32 p = 0;
        g_variant_get(v, "(u)", &p);
        pid = (int)p;
        g_variant_unref(v);
    }
    std::string s;
    read_text_file("/proc/" + std::to_string(pid) + "/comm", s);
    return trim(s);
}

Element describe(const Ref& r, guint32 role, std::uint64_t st, const std::string& process) {
    Element e;
    e.role = role_for(role, has(st, kEditable), has(st, kMultiLine), process);
    e.password = role == kPassword;
    e.enabled = has(st, kEnabled) || has(st, kSensitive);
    e.native = std::make_shared<Ref>(r);
    if (e.role == "element") return e;
    e.name = trim(prop_string(r, "Name"));
    if (e.name.empty()) e.name = trim(prop_string(r, "Description"));
    if (e.name.empty() && e.role == "textbox") e.name = trim(placeholder(r));
    if (role == kTerminal) e.name = "Terminal";  // its name is a window title; the guard needs to know what it is
    if (e.role == "checkbox") e.state = has(st, kChecked) ? " (checked)" : " (unchecked)";
    else if ((e.role == "radio" && has(st, kChecked)) ||
             ((e.role == "tab" || e.role == "item" || e.role == "treeitem" || e.role == "row") && has(st, kSelected)))
        e.state = " (selected)";
    if (has(st, kExpandable)) e.state += has(st, kExpanded) ? " (expanded)" : " (collapsed)";
    e.has_rect = extents(r, &e.rect);
    return e;
}

// Depth-first over what is showing. `visit` returns false to stop.
template <class F>
bool walk(const Ref& r, int depth, int* visited, F&& visit) {
    if (depth > 40 || ++*visited > 3000) return true;
    const guint32 role = role_of(r);
    if (role == 0xFFFFFFFFu) return true;
    const std::uint64_t st = states_of(r);
    if (has(st, kDefunct) || (depth > 0 && !has(st, kShowing))) return true;
    if (!visit(r, role, st)) return false;
    for (auto& k : children(r))
        if (!walk(k, depth + 1, visited, visit)) return false;
    return true;
}

Ref g_last_focus;  // checked first: the guard asks for the focus many times while typing

}  // namespace

bool ready(std::string* err) { return bus(err) != nullptr; }

std::vector<Frame> frames() {
    std::vector<Frame> out;
    for (auto& app : children({"org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root"})) {
        std::string app_name = prop_string(app, "Name");
        int pid = 0;
        if (GVariant* v = call_on(bus(nullptr), "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                                  "GetConnectionUnixProcessID", g_variant_new("(s)", app.bus.c_str()), "(u)")) {
            guint32 p = 0;
            g_variant_get(v, "(u)", &p);
            pid = (int)p;
            g_variant_unref(v);
        }
        for (auto& f : children(app)) {
            const guint32 role = role_of(f);
            if (role != kFrame && role != kDialog && role != kWindow && role != kAlert && role != kFileChooser) continue;
            const std::uint64_t st = states_of(f);
            if (has(st, kDefunct) || !has(st, kShowing)) continue;
            out.push_back({f, pid, app_name, prop_string(f, "Name"), has(st, kActive),
                           role == kDialog || role == kAlert || role == kFileChooser || has(st, kModal)});
        }
    }
    return out;
}

std::vector<Element> elements(const Ref& frame) {
    std::vector<Element> out;
    const std::string process = process_of(frame);
    int visited = 0;
    walk(frame, 0, &visited, [&](const Ref& r, guint32 role, std::uint64_t st) {
        if (role_for(role, has(st, kEditable), has(st, kMultiLine), process) != "element")
            out.push_back(describe(r, role, st, process));
        return out.size() < 600;
    });
    return out;
}

std::string static_text(const Ref& frame, size_t max) {
    std::string out;
    int visited = 0;
    walk(frame, 0, &visited, [&](const Ref& r, guint32 role, std::uint64_t st) {
        // label, static, paragraph, heading, and read-only text
        if (role == 29 || role == 116 || role == 73 || role == 83 || (role == 61 && !has(st, kEditable))) {
            std::string s = trim(prop_string(r, "Name"));
            if (s.empty()) s = trim(text_of(r, 4000));
            if (!s.empty()) out += s + "\n";
        }
        return out.size() < max;
    });
    return out;
}

bool focused(const Ref& frame, Element* out) {
    const std::string process = process_of(frame);
    Ref found;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        found = g_last_focus;
    }
    std::uint64_t st = 0;
    if (found.bus != frame.bus || !has(st = states_of(found), kFocused) || !has(st, kShowing)) {
        found = {};
        int visited = 0;
        walk(frame, 0, &visited, [&](const Ref& r, guint32, std::uint64_t s) {
            if (!has(s, kFocused)) return true;
            found = r;  // keep going: the innermost focused object is the one that takes the keys
            st = s;
            for (auto& k : children(r)) {
                int v = 0;
                walk(k, 1, &v, [&](const Ref& inner, guint32, std::uint64_t is) {
                    if (!has(is, kFocused)) return true;
                    found = inner;
                    st = is;
                    return false;
                });
            }
            return false;
        });
    }
    if (found.bus.empty()) return false;
    *out = describe(found, role_of(found), st, process);
    std::lock_guard<std::mutex> lk(g_mu);
    g_last_focus = found;
    return true;
}

bool element_at(const Ref& frame, int x, int y, Element* out) {
    const std::string process = process_of(frame);
    Ref at = frame, best;
    guint32 best_role = 0;
    std::uint64_t best_states = 0;
    for (int depth = 0; depth < 40; ++depth) {
        GVariant* v = call(at, "org.a11y.atspi.Component", "GetAccessibleAtPoint",
                           g_variant_new("(iiu)", x, y, (guint32)0), "((so))");
        if (!v) break;
        const char* name = nullptr;
        const char* path = nullptr;
        g_variant_get(v, "((&s&o))", &name, &path);
        Ref next{name ? name : "", path ? path : ""};
        g_variant_unref(v);
        if (next.bus.empty() || next.path == "/org/a11y/atspi/null" || next.path == at.path) break;
        at = next;
        const guint32 role = role_of(at);
        const std::uint64_t st = states_of(at);
        // The deepest control wins: a click often lands on a label inside it.
        if (role == kPassword || role_for(role, has(st, kEditable), has(st, kMultiLine), process) != "element") {
            best = at;
            best_role = role;
            best_states = st;
        }
    }
    if (best.bus.empty()) {
        *out = {};
        return true;  // inside the window but not on a control
    }
    *out = describe(best, best_role, best_states, process);
    return true;
}

std::string value(const Element& e) {
    const Ref* r = ref_of(e);
    return r && !e.password && role_of(*r) != kPassword ? text_of(*r, 4001) : std::string();
}

bool alive(const Element& e) {
    const Ref* r = ref_of(e);
    return r && role_of(*r) != 0xFFFFFFFFu && !has(states_of(*r), kDefunct);
}

bool press(const Element& e) {
    const Ref* r = ref_of(e);
    // A text box's action is "activate", which presses Enter: never use it as a click.
    if (!r || e.role == "textbox" || e.role == "document" || e.role == "slider" || e.role == "spinner") return false;
    GVariant* v = call(*r, "org.a11y.atspi.Action", "DoAction", g_variant_new("(i)", 0), "(b)");
    if (!v) return false;
    gboolean ok = FALSE;
    g_variant_get(v, "(b)", &ok);
    g_variant_unref(v);
    return ok;
}

bool grab_focus(const Ref& ref) {
    GVariant* v = call(ref, "org.a11y.atspi.Component", "GrabFocus", nullptr, "(b)");
    if (!v) return false;
    gboolean ok = FALSE;
    g_variant_get(v, "(b)", &ok);
    g_variant_unref(v);
    return ok;
}

bool focus(const Element& e) {
    const Ref* r = ref_of(e);
    return r && grab_focus(*r);
}

#else  // !VC_HAVE_GIO

namespace {
constexpr const char* kNone = "AT-SPI accessibility is not available (built without GLib/GIO).";
}
bool ready(std::string* err) { if (err) *err = kNone; return false; }
std::vector<Frame> frames() { return {}; }
std::vector<Element> elements(const Ref&) { return {}; }
std::string static_text(const Ref&, size_t) { return {}; }
bool focused(const Ref&, Element*) { return false; }
bool element_at(const Ref&, int, int, Element*) { return false; }
std::string value(const Element&) { return {}; }
bool alive(const Element&) { return false; }
bool press(const Element&) { return false; }
bool focus(const Element&) { return false; }
bool grab_focus(const Ref&) { return false; }

#endif

}  // namespace vc::desk::atspi
