// Linux side of the system tools, through the desktop's own services: logind (brightness, lock, power), NetworkManager
// and BlueZ (radios), MPRIS (media), GSettings and the settings portal (dark mode), DDC/CI over /dev/i2c (external
// monitors) and the PulseAudio protocol (pulse_linux.cpp). No helper programs.
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <thread>

#ifdef VC_HAVE_GIO
#define G_SETTINGS_ENABLE_BACKEND
#include <gio/gio.h>
#include <gio/gsettingsbackend.h>
#endif

#include "linux/pulse_linux.h"
#include "posix/system_tools.h"
#include "util.h"

// Last: Xlib defines macros (None, Status, ...) that would break the headers above.
#ifdef VC_HAVE_XTEST
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#endif

namespace vc::tools::uniximpl {
namespace {
namespace fs = std::filesystem;

std::string env_of(const char* k) {
    const char* v = std::getenv(k);
    return v ? v : "";
}
bool desktop_is(const char* name) { return to_lower(env_of("XDG_CURRENT_DESKTOP")).find(name) != std::string::npos; }

std::string file_text(const fs::path& p) {
    std::string s;
    read_text_file(p, s);
    return trim(s);
}

#ifdef VC_HAVE_GIO
struct VariantFree {
    void operator()(GVariant* v) const { g_variant_unref(v); }
};
using Var = std::unique_ptr<GVariant, VariantFree>;

// A method call on the system or session bus. Null on failure, with `error` saying why. `params` is consumed.
Var call(GBusType bus, const char* dest, const char* path, const char* iface, const char* method, GVariant* params,
         std::string* error = nullptr) {
    if (params) g_variant_ref_sink(params);
    GError* e = nullptr;
    GVariant* r = nullptr;
    if (GDBusConnection* c = g_bus_get_sync(bus, nullptr, &e)) {
        g_dbus_connection_set_exit_on_close(c, FALSE);
        r = g_dbus_connection_call_sync(c, dest, path, iface, method, params, nullptr,
                                        G_DBUS_CALL_FLAGS_ALLOW_INTERACTIVE_AUTHORIZATION, 8000, nullptr, &e);
        g_object_unref(c);
    }
    if (e) {
        if (error) {
            g_dbus_error_strip_remote_error(e);
            *error = e->message;
        }
        g_error_free(e);
    }
    if (params) g_variant_unref(params);
    return Var(r);
}

Var get_property(const char* dest, const char* path, const char* iface, const char* name) {
    Var r = call(G_BUS_TYPE_SYSTEM, dest, path, "org.freedesktop.DBus.Properties", "Get",
                 g_variant_new("(ss)", iface, name));
    if (!r) return nullptr;
    GVariant* v = nullptr;
    g_variant_get(r.get(), "(v)", &v);
    return Var(v);
}

bool set_bool_property(const char* dest, const char* path, const char* iface, const char* name, bool value,
                       std::string* error) {
    return call(G_BUS_TYPE_SYSTEM, dest, path, "org.freedesktop.DBus.Properties", "Set",
                g_variant_new("(ssv)", iface, name, g_variant_new_boolean(value)), error) != nullptr;
}
#endif

// ---- brightness -------------------------------------------------------------------------------------------------

// The laptop panel: firmware and platform interfaces are preferred over the raw GPU one, as desktops do.
Screen* panel_screen(std::vector<Screen>& out) {
    std::error_code ec;
    fs::path best;
    int best_rank = 0;
    for (auto it = fs::directory_iterator("/sys/class/backlight", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const std::string type = file_text(it->path() / "type");
        const int rank = type == "firmware" ? 3 : type == "platform" ? 2 : 1;
        if (rank > best_rank) { best = it->path(); best_rank = rank; }
    }
    if (best.empty()) return nullptr;
    const long max = std::atol(file_text(best / "max_brightness").c_str());
    const long cur = std::atol(file_text(best / "brightness").c_str());
    if (max <= 0) return nullptr;
    const std::string name = best.filename().string();
    Screen s;
    s.builtin = true;
    s.percent = static_cast<int>(std::lround(100.0 * cur / max));
    s.set = [name, max](int pct) {
        // Never 0: on many panels that switches the backlight off.
        const long raw = std::max(1L, std::lround(pct / 100.0 * max));
#ifdef VC_HAVE_GIO
        // logind lets the active session set its own backlight without root.
        return call(G_BUS_TYPE_SYSTEM, "org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
                    "org.freedesktop.login1.Session", "SetBrightness",
                    g_variant_new("(ssu)", "backlight", name.c_str(), static_cast<guint32>(raw))) != nullptr;
#else
        (void)raw;
        return false;
#endif
    };
    out.push_back(std::move(s));
    return &out.back();
}

struct I2c {
    int fd = -1;
    explicit I2c(const std::string& dev) : fd(open(dev.c_str(), O_RDWR | O_CLOEXEC)) {
        if (fd >= 0 && ioctl(fd, I2C_SLAVE, 0x37) < 0) { close(fd); fd = -1; }
    }
    ~I2c() { if (fd >= 0) close(fd); }
    I2c(const I2c&) = delete;
    I2c& operator=(const I2c&) = delete;
    bool send(const std::vector<uint8_t>& m) const {
        const bool ok = write(fd, m.data(), m.size()) == static_cast<ssize_t>(m.size());
        std::this_thread::sleep_for(std::chrono::milliseconds(50));  // DDC/CI requires a pause between messages
        return ok;
    }
};

// External monitors answering DDC/CI, on the I2C buses of connected display outputs only. Needs access to /dev/i2c-*
// (the i2c group or a udev uaccess rule); without it the monitor is simply not listed.
void ddc_screens(std::vector<Screen>& out) {
    std::error_code ec;
    for (auto it = fs::directory_iterator("/sys/class/drm", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const fs::path conn = it->path();
        const std::string name = conn.filename().string();
        if (name.find("eDP") != std::string::npos || name.find("LVDS") != std::string::npos ||
            name.find("DSI") != std::string::npos || file_text(conn / "status") != "connected")
            continue;
        std::string bus;
        std::error_code e2;
        const fs::path link = fs::read_symlink(conn / "ddc", e2);
        if (!e2) bus = link.filename().string();
        for (auto sub = fs::directory_iterator(conn, e2); bus.empty() && !e2 && sub != fs::directory_iterator(); sub.increment(e2))
            if (sub->path().filename().string().rfind("i2c-", 0) == 0) bus = sub->path().filename().string();
        if (bus.rfind("i2c-", 0) != 0) continue;
        const std::string dev = "/dev/" + bus;
        I2c i2c(dev);
        if (i2c.fd < 0 || !i2c.send(ddc_get_brightness_request())) continue;
        uint8_t reply[11] = {};
        int cur = 0, max = 0;
        if (read(i2c.fd, reply, sizeof(reply)) != sizeof(reply) || !ddc_parse_brightness_reply(reply, sizeof(reply), cur, max))
            continue;
        Screen s;
        s.percent = static_cast<int>(std::lround(100.0 * cur / max));
        s.set = [dev, max](int pct) {
            I2c w(dev);
            return w.fd >= 0 && w.send(ddc_set_brightness_request(static_cast<int>(std::lround(pct / 100.0 * max))));
        };
        out.push_back(std::move(s));
    }
}

std::vector<Screen> screens() {
    std::vector<Screen> out;
    ddc_screens(out);
    panel_screen(out);
    return out;
}

#ifdef VC_HAVE_GIO
// ---- Wi-Fi (NetworkManager) and Bluetooth (BlueZ) ---------------------------------------------------------------

const char* kNm = "org.freedesktop.NetworkManager";
const char* kNmPath = "/org/freedesktop/NetworkManager";

bool has_wifi_device() {
    Var r = call(G_BUS_TYPE_SYSTEM, kNm, kNmPath, kNm, "GetDevices", nullptr);
    if (!r) return false;
    GVariantIter* it = nullptr;
    const char* path = nullptr;
    bool found = false;
    g_variant_get(r.get(), "(ao)", &it);
    while (!found && g_variant_iter_loop(it, "&o", &path)) {
        Var type = get_property(kNm, path, "org.freedesktop.NetworkManager.Device", "DeviceType");
        found = type && g_variant_is_of_type(type.get(), G_VARIANT_TYPE_UINT32) && g_variant_get_uint32(type.get()) == 2;
    }
    g_variant_iter_free(it);
    return found;
}

std::vector<std::pair<std::string, bool>> bluetooth_adapters() {
    std::vector<std::pair<std::string, bool>> out;  // object path, powered
    Var r = call(G_BUS_TYPE_SYSTEM, "org.bluez", "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", nullptr);
    if (!r) return out;
    Var objects(g_variant_get_child_value(r.get(), 0));
    GVariantIter it;
    g_variant_iter_init(&it, objects.get());
    const char* path = nullptr;
    GVariant* ifaces = nullptr;
    while (g_variant_iter_loop(&it, "{&o@a{sa{sv}}}", &path, &ifaces)) {
        Var adapter(g_variant_lookup_value(ifaces, "org.bluez.Adapter1", G_VARIANT_TYPE("a{sv}")));
        if (!adapter) continue;
        gboolean powered = FALSE;
        g_variant_lookup(adapter.get(), "Powered", "b", &powered);
        out.emplace_back(path, powered != FALSE);
    }
    return out;
}

std::string radios(std::vector<Radio>& out) {
    if (has_wifi_device()) {
        Var v = get_property(kNm, kNmPath, kNm, "WirelessEnabled");
        if (v && g_variant_is_of_type(v.get(), G_VARIANT_TYPE_BOOLEAN))
            out.push_back({"wifi", g_variant_get_boolean(v.get()) != FALSE});
    }
    const auto bt = bluetooth_adapters();
    if (!bt.empty())
        out.push_back({"bluetooth", std::any_of(bt.begin(), bt.end(), [](const auto& a) { return a.second; })});
    return "";
}

std::string set_radio(const std::string& kind, bool on) {
    std::string error;
    if (kind == "wifi") {
        if (!has_wifi_device()) return "Error: no Wi-Fi radio managed by NetworkManager was found";
        if (on) {
            Var hw = get_property(kNm, kNmPath, kNm, "WirelessHardwareEnabled");
            if (hw && !g_variant_get_boolean(hw.get())) return "Error: Wi-Fi is switched off by a hardware switch or airplane mode";
        }
        return set_bool_property(kNm, kNmPath, kNm, "WirelessEnabled", on, &error) ? "" : "Error: could not change Wi-Fi: " + error;
    }
    const auto bt = bluetooth_adapters();
    if (bt.empty()) return "Error: no Bluetooth adapter was found";
    for (const auto& a : bt)
        if (!set_bool_property("org.bluez", a.first.c_str(), "org.bluez.Adapter1", "Powered", on, &error))
            return "Error: could not change Bluetooth: " + error;
    return "";
}

// ---- media (MPRIS) ----------------------------------------------------------------------------------------------

std::vector<std::string> media_players() {
    std::vector<std::string> out;
    Var r = call(G_BUS_TYPE_SESSION, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames", nullptr);
    if (!r) return out;
    GVariantIter* it = nullptr;
    const char* name = nullptr;
    g_variant_get(r.get(), "(as)", &it);
    while (g_variant_iter_loop(it, "&s", &name)) {
        const std::string n = name;
        // playerctld only forwards to another player in this list.
        if (n.rfind("org.mpris.MediaPlayer2.", 0) == 0 && n != "org.mpris.MediaPlayer2.playerctld") out.push_back(n);
    }
    g_variant_iter_free(it);
    return out;
}

// 2 = playing, 1 = paused, 0 = anything else.
int playback_rank(const std::string& player) {
    Var r = call(G_BUS_TYPE_SESSION, player.c_str(), "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "Get",
                 g_variant_new("(ss)", "org.mpris.MediaPlayer2.Player", "PlaybackStatus"));
    if (!r) return 0;
    GVariant* v = nullptr;
    g_variant_get(r.get(), "(v)", &v);
    Var value(v);
    if (!g_variant_is_of_type(v, G_VARIANT_TYPE_STRING)) return 0;
    const std::string s = g_variant_get_string(v, nullptr);
    return s == "Playing" ? 2 : s == "Paused" ? 1 : 0;
}

bool mpris_send(const std::string& action) {
    std::string best;
    int best_rank = -1;
    for (const auto& p : media_players())
        if (const int rank = playback_rank(p); rank > best_rank) { best = p; best_rank = rank; }
    if (best.empty()) return false;
    const char* method = action == "play_pause" ? "PlayPause" : action == "next" ? "Next" : action == "previous" ? "Previous" : "Stop";
    return call(G_BUS_TYPE_SESSION, best.c_str(), "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player", method, nullptr) != nullptr;
}
#endif

// The media key itself, for players that do not speak MPRIS (X11 and XWayland).
bool xtest_media_key(const std::string& action) {
#ifdef VC_HAVE_XTEST
    if (env_of("DISPLAY").empty()) return false;
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return false;
    const KeyCode kc = XKeysymToKeycode(dpy, XStringToKeysym(x11_media_keysym(action).c_str()));
    if (kc) {
        XTestFakeKeyEvent(dpy, kc, True, 0);
        XTestFakeKeyEvent(dpy, kc, False, 0);
        XFlush(dpy);
    }
    XCloseDisplay(dpy);
    return kc != 0;
#else
    (void)action;
    return false;
#endif
}

std::string media(const std::string& action) {
#ifdef VC_HAVE_GIO
    if (mpris_send(action)) return "Sent " + action;
#endif
    if (xtest_media_key(action)) return "Sent " + action;
    return "Error: no media player is running";
}

// ---- lock, dark mode, power -------------------------------------------------------------------------------------

std::string lock_session() {
#ifdef VC_HAVE_GIO
    if (call(G_BUS_TYPE_SESSION, "org.gnome.ScreenSaver", "/org/gnome/ScreenSaver", "org.gnome.ScreenSaver", "Lock", nullptr) ||
        call(G_BUS_TYPE_SESSION, "org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver", "org.freedesktop.ScreenSaver",
             "Lock", nullptr))
        return "";
    std::string error;
    if (call(G_BUS_TYPE_SYSTEM, "org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
             "org.freedesktop.login1.Session", "Lock", nullptr, &error))
        return "";
    return "Error: could not lock the screen: " + error;
#else
    return "Error: this build has no D-Bus support, so it cannot lock the screen";
#endif
}

#ifdef VC_HAVE_GIO
// The settings schema holding the light/dark choice on this desktop, or null. Opening a missing schema would abort.
GSettings* color_settings() {
    const char* id = desktop_is("cinnamon") ? "org.x.apps.portal" : "org.gnome.desktop.interface";
    GSettingsSchemaSource* source = g_settings_schema_source_get_default();
    GSettingsSchema* schema = source ? g_settings_schema_source_lookup(source, id, TRUE) : nullptr;
    if (!schema) return nullptr;
    const bool has_key = g_settings_schema_has_key(schema, "color-scheme");
    g_settings_schema_unref(schema);
    return has_key ? g_settings_new(id) : nullptr;
}

std::string read_dark(bool& dark) {
    // The portal answers on every desktop that has a light/dark setting (GNOME, KDE, ...): 1 = prefer dark.
    Var r = call(G_BUS_TYPE_SESSION, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                 "org.freedesktop.portal.Settings", "Read", g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"));
    if (r) {
        GVariant* v = nullptr;
        g_variant_get(r.get(), "(v)", &v);
        while (v && g_variant_is_of_type(v, G_VARIANT_TYPE_VARIANT)) {
            GVariant* inner = g_variant_get_variant(v);
            g_variant_unref(v);
            v = inner;
        }
        Var value(v);
        if (v && g_variant_is_of_type(v, G_VARIANT_TYPE_UINT32)) {
            dark = g_variant_get_uint32(v) == 1;
            return "";
        }
    }
    if (GSettings* s = color_settings()) {
        gchar* v = g_settings_get_string(s, "color-scheme");
        dark = v && std::string(v) == "prefer-dark";
        g_free(v);
        g_object_unref(s);
        return "";
    }
    return "Error: this desktop has no light/dark setting that can be read";
}

std::string write_dark(bool dark) {
    const char* kUnsupported = "Error: switching dark mode is supported on GNOME-based desktops and Cinnamon only";
    if (desktop_is("kde")) return kUnsupported;  // Plasma ignores GNOME's setting and offers no D-Bus call for its own
    GSettings* s = color_settings();
    if (!s) return kUnsupported;
    // Without the dconf module GLib keeps settings in memory, and the write would silently do nothing.
    GSettingsBackend* backend = g_settings_backend_get_default();
    const bool memory_only = std::string(G_OBJECT_TYPE_NAME(backend)) == "GMemorySettingsBackend";
    g_object_unref(backend);
    const bool ok = !memory_only && g_settings_set_string(s, "color-scheme", dark ? "prefer-dark" : "default");
    g_settings_sync();
    g_object_unref(s);
    return ok ? "" : "Error: could not change the theme";
}

const char* kLogind = "org.freedesktop.login1";
const char* kLogindPath = "/org/freedesktop/login1";
const char* kManager = "org.freedesktop.login1.Manager";

std::string power_check(const std::string& action) {
    const char* method = action == "sleep" ? "CanSuspend" : action == "hibernate" ? "CanHibernate"
                         : action == "restart" ? "CanReboot" : "CanPowerOff";
    std::string error;
    Var r = call(G_BUS_TYPE_SYSTEM, kLogind, kLogindPath, kManager, method, nullptr, &error);
    if (!r) return "Error: cannot control power: " + error;
    const char* answer = nullptr;
    g_variant_get(r.get(), "(&s)", &answer);
    const std::string a = answer ? answer : "";
    if (a == "yes" || a == "challenge") return "";
    return "Error: this PC cannot " + action + " (or this account is not allowed to)";
}

std::string power_now(const std::string& action) {
    std::string error;
    if (action == "shutdown" || action == "restart") {
        const bool restart = action == "restart";
        // Ask the desktop first, so apps with unsaved work can object, as they can on Windows.
        if (desktop_is("kde") && call(G_BUS_TYPE_SESSION, "org.kde.Shutdown", "/Shutdown", "org.kde.Shutdown",
                                      restart ? "logoutAndReboot" : "logoutAndShutdown", nullptr))
            return "";
        if (desktop_is("gnome") && call(G_BUS_TYPE_SESSION, "org.gnome.SessionManager", "/org/gnome/SessionManager",
                                        "org.gnome.SessionManager", restart ? "Reboot" : "Shutdown", nullptr))
            return "";
    }
    const char* method = action == "sleep" ? "Suspend" : action == "hibernate" ? "Hibernate"
                         : action == "restart" ? "Reboot" : "PowerOff";
    if (call(G_BUS_TYPE_SYSTEM, kLogind, kLogindPath, kManager, method, g_variant_new("(b)", TRUE), &error)) return "";
    return "Error: could not " + action + ": " + error;
}
#endif

}  // namespace

SystemBackend native_system_backend() {
    SystemBackend b;
    b.screens = screens;
    add_pulse_audio(b);
    b.media = media;
    b.lock = lock_session;
#ifdef VC_HAVE_GIO
    b.radios = radios;
    b.set_radio = set_radio;
    b.dark = read_dark;
    b.set_dark = write_dark;
    b.power_check = power_check;
    b.power = power_now;
#endif
    return b;
}

}  // namespace vc::tools::uniximpl
