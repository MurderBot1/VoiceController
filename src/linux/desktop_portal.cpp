#include "linux/desktop_portal.h"

#include <unistd.h>

#include <algorithm>
#include <map>
#include <mutex>

#include "util.h"

#ifdef VC_HAVE_GIO
#include <gio/gio.h>
#endif

namespace vc::desk::portal {

#ifdef VC_HAVE_GIO
namespace {

constexpr const char* kDest = "org.freedesktop.portal.Desktop";
constexpr const char* kPath = "/org/freedesktop/portal/desktop";
constexpr const char* kIface = "org.freedesktop.portal.RemoteDesktop";
constexpr const char* kUnavailable =
    "typing on Wayland needs your desktop's Remote Desktop portal (GNOME and KDE have one; this desktop does not).";

std::mutex g_mu;
GDBusConnection* g_bus = nullptr;
std::string g_session;
unsigned g_token = 0;

struct Reply {
    bool done = false;
    guint32 code = 2;
    std::string session;
};

void on_response(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant* params, gpointer data) {
    auto* r = static_cast<Reply*>(data);
    GVariant* results = nullptr;
    g_variant_get(params, "(u@a{sv})", &r->code, &results);
    const char* s = nullptr;
    if (results) {
        if (g_variant_lookup(results, "session_handle", "&s", &s) && s) r->session = s;
        g_variant_unref(results);
    }
    r->done = true;
}

// Calls a portal method that answers through a Request object, and waits for the answer (the user may be asked).
bool request(const char* method, const std::function<GVariant*(const char* token)>& args, Reply* reply) {
    const std::string token = "vc" + std::to_string(getpid()) + "_" + std::to_string(++g_token);
    std::string sender = g_dbus_connection_get_unique_name(g_bus) + 1;  // drop ':'
    std::replace(sender.begin(), sender.end(), '.', '_');
    const std::string path = std::string(kPath) + "/request/" + sender + "/" + token;

    GMainContext* context = g_main_context_new();
    g_main_context_push_thread_default(context);
    guint sub = g_dbus_connection_signal_subscribe(g_bus, kDest, "org.freedesktop.portal.Request", "Response", path.c_str(),
                                                   nullptr, G_DBUS_SIGNAL_FLAGS_NO_MATCH_RULE, on_response, reply, nullptr);
    GVariant* match = g_dbus_connection_call_sync(
        g_bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "AddMatch",
        g_variant_new("(s)", ("type='signal',interface='org.freedesktop.portal.Request',path='" + path + "'").c_str()), nullptr,
        G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, nullptr);
    if (match) g_variant_unref(match);
    GVariant* r = g_dbus_connection_call_sync(g_bus, kDest, kPath, kIface, method, args(token.c_str()), G_VARIANT_TYPE("(o)"),
                                              G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, nullptr);
    if (r) {
        g_variant_unref(r);
        const gint64 deadline = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
        GSource* tick = g_timeout_source_new(200);
        g_source_set_callback(tick, [](gpointer) -> gboolean { return G_SOURCE_CONTINUE; }, nullptr, nullptr);
        g_source_attach(tick, context);
        while (!reply->done && g_get_monotonic_time() < deadline) g_main_context_iteration(context, TRUE);
        g_source_destroy(tick);
        g_source_unref(tick);
    }
    g_dbus_connection_signal_unsubscribe(g_bus, sub);
    g_main_context_pop_thread_default(context);
    g_main_context_unref(context);
    return r && reply->done && reply->code == 0;
}

GVariant* options(const char* token, const char* session_token = nullptr, guint32 types = 0) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string(token));
    if (session_token) g_variant_builder_add(&b, "{sv}", "session_handle_token", g_variant_new_string(session_token));
    if (types) g_variant_builder_add(&b, "{sv}", "types", g_variant_new_uint32(types));
    return g_variant_builder_end(&b);
}

// Makes sure there is an allowed session. `*fresh` = the user has just been asked, so the focus may have changed.
std::string open_session(bool* fresh) {
    *fresh = false;
    if (g_bus && !g_dbus_connection_is_closed(g_bus) && !g_session.empty()) return "";
    g_session.clear();
    if (!g_bus || g_dbus_connection_is_closed(g_bus)) g_bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!g_bus) return "cannot connect to the session D-Bus.";
    Reply created;
    if (!request("CreateSession",
                 [](const char* t) { return g_variant_new("(@a{sv})", options(t, "voicecontroller")); }, &created) ||
        created.session.empty())
        return kUnavailable;
    const std::string session = created.session;
    Reply selected, started;
    if (!request("SelectDevices",
                 [&](const char* t) {
                     return g_variant_new("(o@a{sv})", session.c_str(), options(t, nullptr, 1 /* keyboard */ | 2 /* pointer */));
                 },
                 &selected) ||
        !request("Start",
                 [&](const char* t) { return g_variant_new("(os@a{sv})", session.c_str(), "", options(t)); }, &started))
        return "you did not allow VoiceController to control the keyboard (the desktop asks once).";
    g_session = session;
    *fresh = true;
    return "";
}

GVariant* no_options() { return g_variant_new_array(G_VARIANT_TYPE("{sv}"), nullptr, 0); }

bool notify(const char* method, GVariant* params) {
    GVariant* r = g_dbus_connection_call_sync(g_bus, kDest, kPath, kIface, method, params, nullptr, G_DBUS_CALL_FLAGS_NONE,
                                              2000, nullptr, nullptr);
    if (!r) {
        g_session.clear();  // the desktop closed it; ask again next time
        return false;
    }
    g_variant_unref(r);
    return true;
}

bool keysym(guint32 sym, bool down) {
    return notify("NotifyKeyboardKeysym",
                  g_variant_new("(o@a{sv}iu)", g_session.c_str(), no_options(), (gint32)sym, (guint32)(down ? 1 : 0)));
}

guint32 keysym_for(const std::string& name) {
    static const std::map<std::string, guint32> m = {
        {"Return", 0xff0d}, {"Tab", 0xff09}, {"Escape", 0xff1b}, {"space", 0x20}, {"BackSpace", 0xff08}, {"Delete", 0xffff},
        {"Insert", 0xff63}, {"Home", 0xff50}, {"End", 0xff57}, {"Prior", 0xff55}, {"Next", 0xff56}, {"Up", 0xff52},
        {"Down", 0xff54}, {"Left", 0xff51}, {"Right", 0xff53}, {"Print", 0xff61}, {"plus", '+'}, {"minus", '-'},
        {"equal", '='}, {"comma", ','}, {"period", '.'}, {"slash", '/'}, {"semicolon", ';'}, {"apostrophe", '\''},
        {"backslash", '\\'}, {"grave", '`'}, {"bracketleft", '['}, {"bracketright", ']'}, {"Control_L", 0xffe3},
        {"Shift_L", 0xffe1}, {"Alt_L", 0xffe9}, {"Super_L", 0xffeb},
    };
    auto it = m.find(name);
    if (it != m.end()) return it->second;
    if (name.size() == 1) return (guint32)(unsigned char)name[0];
    if (name.size() >= 2 && name[0] == 'F') return 0xffbe + std::stoi(name.substr(1)) - 1;
    return 0;
}

constexpr const char* kJustAllowed =
    "keyboard control has just been allowed; click the window the text should go to and ask again.";

}  // namespace

std::string key(const tools::uniximpl::Hotkey& h) {
    std::lock_guard<std::mutex> lk(g_mu);
    bool fresh = false;
    std::string err = open_session(&fresh);
    if (!err.empty()) return err;
    if (fresh) return kJustAllowed;
    std::vector<guint32> mods;
    for (auto& m : h.mods) mods.push_back(keysym_for(tools::uniximpl::x11_modifier_keysym(m)));
    guint32 sym = 0;
    if (!h.key.empty()) {
        sym = keysym_for(tools::uniximpl::x11_keysym_for_key(h.key));
        if (!sym) return "unknown key '" + h.key + "'";
    }
    bool ok = true;
    for (guint32 m : mods) ok = ok && keysym(m, true);
    if (sym) ok = ok && keysym(sym, true) && keysym(sym, false);
    for (auto it = mods.rbegin(); it != mods.rend(); ++it) keysym(*it, false);
    return ok ? "" : "the desktop refused the key press.";
}

std::string type(const std::string& utf8, const StillOk& still_ok) {
    std::lock_guard<std::mutex> lk(g_mu);
    bool fresh = false;
    std::string err = open_session(&fresh);
    if (!err.empty()) return err;
    if (fresh) return kJustAllowed;
    int sent = 0;
    for (wchar_t wc : widen(utf8)) {
        const guint32 cp = (guint32)wc;
        if (cp == '\r') continue;
        if (sent++ % 20 == 0 && still_ok && !still_ok()) return "stopped typing (cancelled or the focus moved).";
        const guint32 sym = cp == '\n' ? 0xff0d : cp == '\t' ? 0xff09 : cp < 0x100 ? cp : 0x01000000u | cp;
        if (!keysym(sym, true) || !keysym(sym, false)) return "the desktop stopped accepting keys.";
        usleep(3000);
    }
    return "";
}

std::string scroll(const tools::uniximpl::ScrollSpec& s) {
    std::lock_guard<std::mutex> lk(g_mu);
    bool fresh = false;
    std::string err = open_session(&fresh);
    if (!err.empty()) return err;
    const guint32 axis = s.direction == "up" || s.direction == "down" ? 0 : 1;
    const gint32 steps = s.direction == "up" || s.direction == "left" ? -s.amount : s.amount;
    return notify("NotifyPointerAxisDiscrete", g_variant_new("(o@a{sv}ui)", g_session.c_str(), no_options(), axis, steps))
               ? ""
               : "the desktop refused to scroll.";
}

#else  // !VC_HAVE_GIO

namespace {
constexpr const char* kNone = "typing on Wayland is not available (built without GLib/GIO).";
}
std::string key(const tools::uniximpl::Hotkey&) { return kNone; }
std::string type(const std::string&, const StillOk&) { return kNone; }
std::string scroll(const tools::uniximpl::ScrollSpec&) { return kNone; }

#endif

}  // namespace vc::desk::portal
