// Wayland: screenshots through org.freedesktop.portal.Screenshot, recording through org.freedesktop.portal.ScreenCast
// and its PipeWire stream. The desktop asks the user what to share; there is no other way in. libpipewire is the
// system's own (loaded when first needed; only its headers are used at build time).
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <ctime>
#include <thread>

#ifdef VC_HAVE_GIO
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#endif

#if defined(VC_HAVE_GIO) && defined(VC_HAVE_PIPEWIRE)
#include <dlfcn.h>
#include <pipewire/pipewire.h>
#include <spa/param/format-utils.h>
#include <spa/param/video/format-utils.h>
#define VC_PORTAL_RECORDING
#endif

#include "linux/capture_linux.h"
#include "util.h"

namespace vc::capture::posix {
namespace {

#ifdef VC_HAVE_GIO

constexpr const char* kBus = "org.freedesktop.portal.Desktop";
constexpr const char* kPath = "/org/freedesktop/portal/desktop";

// One connection with its own main context, so the answers arrive on the calling thread.
class Portal {
public:
    Portal() : context_(g_main_context_new()) {
        g_main_context_push_thread_default(context_);
        bus_ = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    }
    ~Portal() {
        if (bus_) g_object_unref(bus_);
        g_main_context_pop_thread_default(context_);
        g_main_context_unref(context_);
    }
    GDBusConnection* bus() const { return bus_; }

    bool has(const char* interface) {
        if (!bus_) return false;
        GVariant* v = g_dbus_connection_call_sync(bus_, kBus, kPath, "org.freedesktop.DBus.Properties", "Get",
                                                  g_variant_new("(ss)", interface, "version"), nullptr,
                                                  G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, nullptr);
        if (v) g_variant_unref(v);
        return v != nullptr;
    }

    static std::string token() {
        static std::atomic<int> n{0};
        return "vc" + std::to_string(getpid()) + "_" + std::to_string(++n);
    }

    // Calls a method whose answer comes as a Request "Response" signal. `params` gets the request token and returns the
    // arguments. The results dictionary, or null with `error` set.
    template <class Params>
    GVariant* request(const char* interface, const char* method, Params params, const std::atomic<bool>* cancel,
                      std::string& error) {
        if (!bus_) { error = "there is no session bus"; return nullptr; }
        const std::string handle = token();
        std::string sender = g_dbus_connection_get_unique_name(bus_) + 1;  // without ':'
        for (char& c : sender)
            if (c == '.') c = '_';
        const std::string path = std::string(kPath) + "/request/" + sender + "/" + handle;
        struct Answer {
            bool done = false;
            guint32 code = 2;
            GVariant* results = nullptr;
        } answer;
        const guint sub = g_dbus_connection_signal_subscribe(
            bus_, kBus, "org.freedesktop.portal.Request", "Response", path.c_str(), nullptr, G_DBUS_SIGNAL_FLAGS_NO_MATCH_RULE,
            [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant* p, gpointer data) {
                auto* a = static_cast<Answer*>(data);
                g_variant_get(p, "(u@a{sv})", &a->code, &a->results);
                a->done = true;
            },
            &answer, nullptr);
        // Signals addressed to this connection arrive without a match rule; the rule covers portals that broadcast.
        const std::string rule = "type='signal',interface='org.freedesktop.portal.Request',member='Response',path='" + path + "'";
        match("AddMatch", rule);

        GError* e = nullptr;
        GVariant* reply = g_dbus_connection_call_sync(bus_, kBus, kPath, interface, method, params(handle), nullptr,
                                                      G_DBUS_CALL_FLAGS_NONE, 30000, nullptr, &e);
        if (!reply) {
            error = std::string("the desktop portal refused: ") + (e ? e->message : "no answer");
        } else {
            g_variant_unref(reply);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
            while (!answer.done && std::chrono::steady_clock::now() < deadline && !(cancel && cancel->load())) {
                if (!g_main_context_iteration(context_, FALSE)) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            if (!answer.done) {
                error = "nobody answered the screen sharing question";
                if (GVariant* c = g_dbus_connection_call_sync(bus_, kBus, path.c_str(), "org.freedesktop.portal.Request", "Close",
                                                              nullptr, nullptr, G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, nullptr))
                    g_variant_unref(c);
            } else if (answer.code != 0) {
                error = "the screen was not shared (the request was declined or cancelled)";
            }
        }
        if (e) g_error_free(e);
        g_dbus_connection_signal_unsubscribe(bus_, sub);
        match("RemoveMatch", rule);
        if (answer.done && answer.code == 0) return answer.results;
        if (answer.results) g_variant_unref(answer.results);
        return nullptr;
    }

private:
    void match(const char* method, const std::string& rule) {
        if (GVariant* v = g_dbus_connection_call_sync(bus_, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                      "org.freedesktop.DBus", method, g_variant_new("(s)", rule.c_str()),
                                                      nullptr, G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, nullptr))
            g_variant_unref(v);
    }

    GMainContext* context_;
    GDBusConnection* bus_ = nullptr;
};

GVariantBuilder options(const std::string& handle) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string(handle.c_str()));
    return b;
}

#endif  // VC_HAVE_GIO

#ifdef VC_PORTAL_RECORDING

struct Pw {
#define VC_PW(name) decltype(&::name) name = nullptr
    VC_PW(pw_init);
    VC_PW(pw_thread_loop_new);
    VC_PW(pw_thread_loop_get_loop);
    VC_PW(pw_thread_loop_start);
    VC_PW(pw_thread_loop_stop);
    VC_PW(pw_thread_loop_destroy);
    VC_PW(pw_thread_loop_lock);
    VC_PW(pw_thread_loop_unlock);
    VC_PW(pw_context_new);
    VC_PW(pw_context_destroy);
    VC_PW(pw_context_connect_fd);
    VC_PW(pw_core_disconnect);
    VC_PW(pw_properties_new);
    VC_PW(pw_stream_new);
    VC_PW(pw_stream_add_listener);
    VC_PW(pw_stream_connect);
    VC_PW(pw_stream_destroy);
    VC_PW(pw_stream_dequeue_buffer);
    VC_PW(pw_stream_queue_buffer);
    VC_PW(pw_stream_update_params);
#undef VC_PW
    bool ok = false;

    Pw() {
        void* lib = dlopen("libpipewire-0.3.so.0", RTLD_NOW);
        if (!lib) return;
        ok = true;
        auto load = [&](auto& f, const char* n) {
            f = reinterpret_cast<std::decay_t<decltype(f)>>(dlsym(lib, n));
            if (!f) ok = false;
        };
#define VC_PW(name) load(name, #name)
        VC_PW(pw_init);
        VC_PW(pw_thread_loop_new);
        VC_PW(pw_thread_loop_get_loop);
        VC_PW(pw_thread_loop_start);
        VC_PW(pw_thread_loop_stop);
        VC_PW(pw_thread_loop_destroy);
        VC_PW(pw_thread_loop_lock);
        VC_PW(pw_thread_loop_unlock);
        VC_PW(pw_context_new);
        VC_PW(pw_context_destroy);
        VC_PW(pw_context_connect_fd);
        VC_PW(pw_core_disconnect);
        VC_PW(pw_properties_new);
        VC_PW(pw_stream_new);
        VC_PW(pw_stream_add_listener);
        VC_PW(pw_stream_connect);
        VC_PW(pw_stream_destroy);
        VC_PW(pw_stream_dequeue_buffer);
        VC_PW(pw_stream_queue_buffer);
        VC_PW(pw_stream_update_params);
#undef VC_PW
        if (ok) pw_init(nullptr, nullptr);
    }
};

const Pw& pw() {
    static const Pw p;
    return p;
}

// The frames of one shared screen or window.
class CastSource : public FrameSource {
public:
    CastSource() = default;

    bool open(const Target& t, bool cursor, const std::atomic<bool>* cancel, std::string& error) {
        portal_ = std::make_unique<Portal>();
        const char* cast = "org.freedesktop.portal.ScreenCast";
        const std::string session_token = Portal::token();
        GVariant* r = portal_->request(cast, "CreateSession", [&](const std::string& h) {
            GVariantBuilder b = options(h);
            g_variant_builder_add(&b, "{sv}", "session_handle_token", g_variant_new_string(session_token.c_str()));
            return g_variant_new("(a{sv})", &b);
        }, cancel, error);
        if (!r) return false;
        const gchar* session = nullptr;
        if (g_variant_lookup(r, "session_handle", "&s", &session)) session_ = session;
        g_variant_unref(r);
        if (session_.empty()) { error = "the desktop portal gave no session"; return false; }

        r = portal_->request(cast, "SelectSources", [&](const std::string& h) {
            GVariantBuilder b = options(h);
            const guint32 types = t.kind == Target::Kind::Window ? 2u : 1u;
            g_variant_builder_add(&b, "{sv}", "types", g_variant_new_uint32(types));
            g_variant_builder_add(&b, "{sv}", "multiple", g_variant_new_boolean(FALSE));
            if (cursor) g_variant_builder_add(&b, "{sv}", "cursor_mode", g_variant_new_uint32(2));  // drawn into the picture
            return g_variant_new("(oa{sv})", session_.c_str(), &b);
        }, cancel, error);
        if (!r) return false;
        g_variant_unref(r);

        r = portal_->request(cast, "Start", [&](const std::string& h) {
            GVariantBuilder b = options(h);
            return g_variant_new("(osa{sv})", session_.c_str(), "", &b);
        }, cancel, error);
        if (!r) return false;
        guint32 node = 0;
        if (GVariant* streams = g_variant_lookup_value(r, "streams", G_VARIANT_TYPE("a(ua{sv})"))) {
            if (g_variant_n_children(streams) > 0) {
                GVariant* first = g_variant_get_child_value(streams, 0);
                g_variant_get_child(first, 0, "u", &node);
                g_variant_unref(first);
            }
            g_variant_unref(streams);
        }
        g_variant_unref(r);
        if (!node) { error = "nothing was shared"; return false; }

        GVariantBuilder b;
        g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
        GUnixFDList* fds = nullptr;
        GError* e = nullptr;
        GVariant* reply = g_dbus_connection_call_with_unix_fd_list_sync(
            portal_->bus(), kBus, kPath, cast, "OpenPipeWireRemote", g_variant_new("(oa{sv})", session_.c_str(), &b),
            G_VARIANT_TYPE("(h)"), G_DBUS_CALL_FLAGS_NONE, 30000, nullptr, &fds, nullptr, &e);
        int fd = -1;
        if (reply) {
            gint32 index = 0;
            g_variant_get(reply, "(h)", &index);
            if (fds) fd = g_unix_fd_list_get(fds, index, nullptr);
            g_variant_unref(reply);
        }
        if (fds) g_object_unref(fds);
        if (e) g_error_free(e);
        if (fd < 0) { error = "PipeWire access was not given"; return false; }
        return connect(fd, node, error);
    }

    ~CastSource() override {
        if (loop_) pw().pw_thread_loop_stop(loop_);
        if (stream_) pw().pw_stream_destroy(stream_);
        if (core_) pw().pw_core_disconnect(core_);
        if (context_) pw().pw_context_destroy(context_);
        if (loop_) pw().pw_thread_loop_destroy(loop_);
        if (portal_ && !session_.empty())
            if (GVariant* v = g_dbus_connection_call_sync(portal_->bus(), kBus, session_.c_str(), "org.freedesktop.portal.Session",
                                                          "Close", nullptr, nullptr, G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr))
                g_variant_unref(v);
    }

    bool poll(Image& out) override {
        std::lock_guard<std::mutex> lk(mu_);
        if (!fresh_) return false;
        out = latest_;
        fresh_ = false;
        return true;
    }

    bool gone() override { return gone_; }

private:
    bool connect(int fd, guint32 node, std::string& error) {
        loop_ = pw().pw_thread_loop_new("vc-screencast", nullptr);
        if (loop_) context_ = pw().pw_context_new(pw().pw_thread_loop_get_loop(loop_), nullptr, 0);
        if (context_) core_ = pw().pw_context_connect_fd(context_, fd, nullptr, 0);  // owns fd from here
        else close(fd);
        if (!core_) { error = "could not connect to PipeWire"; return false; }
        stream_ = pw().pw_stream_new(core_, "VoiceController screen recording",
                                     pw().pw_properties_new(PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture",
                                                            PW_KEY_MEDIA_ROLE, "Screen", nullptr));
        if (!stream_) { error = "could not create a PipeWire stream"; return false; }

        events_.version = PW_VERSION_STREAM_EVENTS;
        events_.state_changed = [](void* data, enum pw_stream_state old, enum pw_stream_state state, const char*) {
            if (state == PW_STREAM_STATE_ERROR || (old == PW_STREAM_STATE_STREAMING && state == PW_STREAM_STATE_UNCONNECTED))
                static_cast<CastSource*>(data)->gone_ = true;
        };
        events_.param_changed = [](void* data, uint32_t id, const struct spa_pod* param) {
            static_cast<CastSource*>(data)->format(id, param);
        };
        events_.process = [](void* data) { static_cast<CastSource*>(data)->process(); };
        pw().pw_stream_add_listener(stream_, &listener_, &events_, this);

        std::uint8_t buffer[1024];
        struct spa_pod_builder builder;
        spa_pod_builder_init(&builder, buffer, sizeof(buffer));
        struct spa_rectangle size = {1280, 720}, smallest = {1, 1}, largest = {16384, 16384};
        struct spa_fraction rate = {30, 1}, slowest = {0, 1}, fastest = {60, 1};
        const struct spa_pod* params[1];
        params[0] = static_cast<const struct spa_pod*>(spa_pod_builder_add_object(
            &builder, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
            SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
            SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
            SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(5, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRx,
                                                            SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_RGBx,
                                                            SPA_VIDEO_FORMAT_RGBA),
            SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(&size, &smallest, &largest),
            SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&rate, &slowest, &fastest)));

        if (pw().pw_thread_loop_start(loop_) < 0) { error = "could not start PipeWire"; return false; }
        pw().pw_thread_loop_lock(loop_);
        const int rc = pw().pw_stream_connect(stream_, PW_DIRECTION_INPUT, node,
                                              static_cast<enum pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS),
                                              params, 1);
        pw().pw_thread_loop_unlock(loop_);
        if (rc < 0) { error = "could not read the shared screen"; return false; }
        return true;
    }

    void format(uint32_t id, const struct spa_pod* param) {
        if (!param || id != SPA_PARAM_Format) return;
        uint32_t type = 0, subtype = 0;
        if (spa_format_parse(param, &type, &subtype) < 0 || type != SPA_MEDIA_TYPE_video || subtype != SPA_MEDIA_SUBTYPE_raw) return;
        struct spa_video_info_raw info {};
        if (spa_format_video_raw_parse(param, &info) < 0) return;
        width_ = (int)info.size.width;
        height_ = (int)info.size.height;
        swap_ = info.format == SPA_VIDEO_FORMAT_RGBx || info.format == SPA_VIDEO_FORMAT_RGBA;
        // Only memory we can read directly (no GPU handles).
        std::uint8_t buffer[512];
        struct spa_pod_builder builder;
        spa_pod_builder_init(&builder, buffer, sizeof(buffer));
        const struct spa_pod* params[1];
        params[0] = static_cast<const struct spa_pod*>(spa_pod_builder_add_object(
            &builder, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
            SPA_PARAM_BUFFERS_dataType, SPA_POD_Int((1 << SPA_DATA_MemPtr) | (1 << SPA_DATA_MemFd))));
        pw().pw_stream_update_params(stream_, params, 1);
    }

    void process() {
        struct pw_buffer* b = nullptr;
        while (struct pw_buffer* next = pw().pw_stream_dequeue_buffer(stream_)) {  // only the newest one matters
            if (b) pw().pw_stream_queue_buffer(stream_, b);
            b = next;
        }
        if (!b) return;
        const struct spa_data& d = b->buffer->datas[0];
        if (d.data && d.chunk && d.chunk->size && width_ > 0 && height_ > 0) {
            const int stride = d.chunk->stride > 0 ? d.chunk->stride : width_ * 4;
            const size_t need = (size_t)stride * (height_ - 1) + (size_t)width_ * 4;
            if (d.chunk->offset + need <= d.maxsize) {
                std::lock_guard<std::mutex> lk(mu_);
                latest_.width = width_;
                latest_.height = height_;
                latest_.bgra.resize((size_t)width_ * height_ * 4);
                const auto* src = static_cast<const unsigned char*>(d.data) + d.chunk->offset;
                for (int y = 0; y < height_; ++y)
                    std::memcpy(&latest_.bgra[(size_t)y * width_ * 4], src + (size_t)y * stride, (size_t)width_ * 4);
                for (size_t i = 0; i < latest_.bgra.size(); i += 4) {
                    if (swap_) std::swap(latest_.bgra[i], latest_.bgra[i + 2]);
                    latest_.bgra[i + 3] = 255;
                }
                fresh_ = true;
            }
        }
        pw().pw_stream_queue_buffer(stream_, b);
    }

    std::unique_ptr<Portal> portal_;
    std::string session_;
    struct pw_thread_loop* loop_ = nullptr;
    struct pw_context* context_ = nullptr;
    struct pw_core* core_ = nullptr;
    struct pw_stream* stream_ = nullptr;
    struct pw_stream_events events_ {};
    struct spa_hook listener_ {};
    std::mutex mu_;
    Image latest_;
    bool fresh_ = false;
    std::atomic<bool> gone_{false};
    int width_ = 0, height_ = 0;
    bool swap_ = false;
};

#endif  // VC_PORTAL_RECORDING

}  // namespace

bool portal_available(bool recording, std::string& error) {
#ifdef VC_HAVE_GIO
    Portal p;
    if (!recording) {
        if (p.has("org.freedesktop.portal.Screenshot")) return true;
        error = "this Wayland desktop has no screenshot portal (install your desktop's xdg-desktop-portal)";
        return false;
    }
#ifdef VC_PORTAL_RECORDING
    if (!p.has("org.freedesktop.portal.ScreenCast")) {
        error = "this Wayland desktop has no screen recording portal";
        return false;
    }
    if (!pw().ok) {
        error = "screen recording on Wayland needs PipeWire, which this system does not have";
        return false;
    }
    return true;
#else
    error = "this build cannot record a Wayland screen";
    return false;
#endif
#else
    (void)recording;
    error = "this build cannot capture a Wayland screen";
    return false;
#endif
}

bool portal_screenshot(bool interactive, Image& out, std::string& error, const std::atomic<bool>* cancel) {
#ifdef VC_HAVE_GIO
    Portal p;
    const std::time_t before = std::time(nullptr);
    GVariant* r = p.request("org.freedesktop.portal.Screenshot", "Screenshot", [&](const std::string& h) {
        GVariantBuilder b = options(h);
        g_variant_builder_add(&b, "{sv}", "interactive", g_variant_new_boolean(interactive));
        return g_variant_new("(sa{sv})", "", &b);
    }, cancel, error);
    if (!r) return false;
    const gchar* uri = nullptr;
    gchar* path = g_variant_lookup(r, "uri", "&s", &uri) ? g_filename_from_uri(uri, nullptr, nullptr) : nullptr;
    g_variant_unref(r);
    if (!path) { error = "the desktop gave no picture"; return false; }
    const bool ok = decode_png_file(path, out);
    // The desktop wrote a file just for this request; the app keeps its own copy (or none, for reading the screen).
    struct stat st {};
    if (stat(path, &st) == 0 && st.st_mtime >= before - 2) unlink(path);
    g_free(path);
    if (!ok) error = "the desktop's picture could not be read";
    return ok;
#else
    (void)interactive;
    (void)out;
    (void)cancel;
    error = "this build cannot capture a Wayland screen";
    return false;
#endif
}

Source portal_source(const Target& t, const SourceOptions& o) {
    Source s;
#ifdef VC_PORTAL_RECORDING
    if (t.kind == Target::Kind::Region) {
        s.error = "a region cannot be recorded on Wayland; record a screen or a window";
        return s;
    }
    auto cast = std::make_unique<CastSource>();
    if (!cast->open(t, o.cursor, o.cancel, s.error)) return s;
    s.frames = std::move(cast);
    if (o.system_audio) s.system_audio = open_system_audio(s.note);
#else
    (void)t;
    (void)o;
    s.error = "this build cannot record a Wayland screen";
#endif
    return s;
}

}  // namespace vc::capture::posix
