// Linux screen capture: X11 (XShm / XGetImage, XRandR monitors, XComposite window contents, XFixes pointer), system
// sound through PulseAudio/PipeWire, user folders. Wayland sessions go to capture_portal.cpp.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <sstream>

#ifdef VC_HAVE_X11
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#ifdef VC_HAVE_XSHM
#include <X11/extensions/XShm.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#endif
#endif

#ifdef VC_HAVE_GIO
#include <gio/gio.h>
#endif

#include "linux/capture_linux.h"
#include "../../third_party/miniaudio/miniaudio.h"
#include "posix/tools_unix_common.h"
#include "util.h"

namespace vc::capture::posix {
namespace {

std::string env(const char* k) {
    const char* v = std::getenv(k);
    return v ? std::string(v) : std::string();
}

bool wayland() {
    return tools::uniximpl::current_session() == tools::uniximpl::Session::WaylandDesktop;
}

class Loopback : public AudioStream {
public:
    bool open() {
        const ma_backend backends[] = {ma_backend_pulseaudio};
        if (ma_context_init(backends, 1, nullptr, &context_) != MA_SUCCESS) return false;
        have_context_ = true;
        ma_device_id id;
        std::memset(&id, 0, sizeof(id));
        std::snprintf(id.pulse, sizeof(id.pulse), "%s", "@DEFAULT_MONITOR@");
        ma_device_config config = ma_device_config_init(ma_device_type_capture);
        config.capture.pDeviceID = &id;
        config.capture.format = ma_format_s16;
        config.capture.channels = PcmQueue::kChannels;
        config.sampleRate = PcmQueue::kRate;
        config.pUserData = this;
        config.dataCallback = [](ma_device* d, void*, const void* in, ma_uint32 frames) {
            static_cast<Loopback*>(d->pUserData)->queue.push(static_cast<const short*>(in),
                                                             (size_t)frames * PcmQueue::kChannels);
        };
        if (ma_device_init(&context_, &config, &device_) != MA_SUCCESS) return false;
        have_device_ = true;
        return ma_device_start(&device_) == MA_SUCCESS;
    }
    ~Loopback() override {
        if (have_device_) ma_device_uninit(&device_);
        if (have_context_) ma_context_uninit(&context_);
    }

private:
    ma_context context_{};
    ma_device device_{};
    bool have_context_ = false, have_device_ = false;
};

#ifdef VC_HAVE_X11

// ---- libraries that are on every desktop but whose headers are not needed

struct RandrMonitor {  // XRRMonitorInfo
    Atom name;
    Bool primary, automatic;
    int noutput, x, y, width, height, mwidth, mheight;
    unsigned long* outputs;
};
struct CursorImage {  // XFixesCursorImage
    short x, y;
    unsigned short width, height, xhot, yhot;
    unsigned long serial;
    unsigned long* pixels;
    Atom atom;
    const char* name;
};

struct Extras {
    RandrMonitor* (*get_monitors)(Display*, ::Window, Bool, int*) = nullptr;
    void (*free_monitors)(RandrMonitor*) = nullptr;
    void (*redirect_window)(Display*, ::Window, int) = nullptr;
    void (*unredirect_window)(Display*, ::Window, int) = nullptr;
    Pixmap (*name_window_pixmap)(Display*, ::Window) = nullptr;
    CursorImage* (*cursor_image)(Display*) = nullptr;
    Extras() {
        auto sym = [](void* lib, const char* n, auto& out) {
            if (lib) out = reinterpret_cast<std::decay_t<decltype(out)>>(dlsym(lib, n));
        };
        void* rr = dlopen("libXrandr.so.2", RTLD_NOW);
        sym(rr, "XRRGetMonitors", get_monitors);
        sym(rr, "XRRFreeMonitors", free_monitors);
        void* composite = dlopen("libXcomposite.so.1", RTLD_NOW);
        sym(composite, "XCompositeRedirectWindow", redirect_window);
        sym(composite, "XCompositeUnredirectWindow", unredirect_window);
        sym(composite, "XCompositeNameWindowPixmap", name_window_pixmap);
        void* fixes = dlopen("libXfixes.so.3", RTLD_NOW);
        sym(fixes, "XFixesGetCursorImage", cursor_image);
    }
};

const Extras& extras() {
    static const Extras e;
    return e;
}

std::atomic<int> g_x_errors{0};
int count_x_error(Display*, XErrorEvent*) {
    ++g_x_errors;
    return 0;
}

// A connection of its own; errors (a window that just closed) are counted instead of ending the process.
struct X {
    Display* d = XOpenDisplay(nullptr);
    X() {
        static std::once_flag once;
        std::call_once(once, [] { XSetErrorHandler(count_x_error); });
    }
    ~X() {
        if (d) XCloseDisplay(d);
    }
    ::Window root() const { return DefaultRootWindow(d); }
    Atom atom(const char* n) const { return XInternAtom(d, n, False); }
};

std::vector<unsigned long> property(const X& x, ::Window w, const char* name) {
    std::vector<unsigned long> out;
    Atom type = 0;
    int format = 0;
    unsigned long n = 0, rest = 0;
    unsigned char* data = nullptr;
    if (XGetWindowProperty(x.d, w, x.atom(name), 0, 4096, False, AnyPropertyType, &type, &format, &n, &rest, &data) == Success &&
        data && format == 32) {
        const auto* v = reinterpret_cast<const unsigned long*>(data);
        out.assign(v, v + n);
    }
    if (data) XFree(data);
    return out;
}

std::string text_property(const X& x, ::Window w, const char* name) {
    std::string out;
    Atom type = 0;
    int format = 0;
    unsigned long n = 0, rest = 0;
    unsigned char* data = nullptr;
    if (XGetWindowProperty(x.d, w, x.atom(name), 0, 1024, False, AnyPropertyType, &type, &format, &n, &rest, &data) == Success &&
        data && format == 8)
        out.assign(reinterpret_cast<const char*>(data), n);
    if (data) XFree(data);
    return out;
}

bool window_rect(const X& x, ::Window w, Rect& out, bool* viewable = nullptr) {
    XWindowAttributes a{};
    if (!XGetWindowAttributes(x.d, w, &a)) return false;
    int rx = 0, ry = 0;
    ::Window child = 0;
    if (!XTranslateCoordinates(x.d, w, a.root, 0, 0, &rx, &ry, &child)) return false;
    out = {rx, ry, a.width, a.height};
    if (viewable) *viewable = a.map_state == IsViewable;
    return true;
}

bool describe(const X& x, ::Window w, Window& out) {
    bool viewable = false;
    if (!window_rect(x, w, out.r, &viewable)) return false;
    for (unsigned long type : property(x, w, "_NET_WM_WINDOW_TYPE"))
        if (type == x.atom("_NET_WM_WINDOW_TYPE_DESKTOP") || type == x.atom("_NET_WM_WINDOW_TYPE_DOCK")) return false;
    out.id = w;
    out.minimized = !viewable;
    out.title = text_property(x, w, "_NET_WM_NAME");
    if (out.title.empty()) out.title = text_property(x, w, "WM_NAME");
    const auto pid = property(x, w, "_NET_WM_PID");
    if (!pid.empty()) {
        out.pid = (int)pid[0];
        std::ifstream f("/proc/" + std::to_string(out.pid) + "/comm");
        std::getline(f, out.process);
    }
    if (out.process.empty()) {
        XClassHint hint{};
        if (XGetClassHint(x.d, w, &hint)) {
            if (hint.res_class) out.process = hint.res_class;
            if (hint.res_name) XFree(hint.res_name);
            if (hint.res_class) XFree(hint.res_class);
        }
    }
    return true;
}

// 32 bits per pixel, whatever the visual's order of red and blue.
bool to_bgra(const XImage* img, Image& out) {
    if (!img || img->bits_per_pixel != 32 || img->width <= 0 || img->height <= 0) return false;
    const bool swap = img->red_mask == 0xff;
    out.width = img->width;
    out.height = img->height;
    out.bgra.resize((size_t)out.width * out.height * 4);
    for (int y = 0; y < out.height; ++y) {
        const auto* src = reinterpret_cast<const unsigned char*>(img->data) + (size_t)y * img->bytes_per_line;
        unsigned char* dst = &out.bgra[(size_t)y * out.width * 4];
        std::memcpy(dst, src, (size_t)out.width * 4);
        for (int i = 0; i < out.width * 4; i += 4) {
            if (swap) std::swap(dst[i], dst[i + 2]);
            dst[i + 3] = 255;
        }
    }
    return true;
}

class X11Source : public FrameSource {
public:
    X11Source(const Target& t, bool cursor) : target_(t), cursor_(cursor) {}

    bool open(std::string& error) {
        if (!x_.d) { error = "cannot connect to the X server"; return false; }
        if (target_.kind == Target::Kind::Window && extras().redirect_window && extras().name_window_pixmap) {
            // The window's own content, also where other windows cover it.
            g_x_errors = 0;
            extras().redirect_window(x_.d, (::Window)target_.window, 0 /* automatic */);
            XSync(x_.d, False);
            redirected_ = g_x_errors == 0;
        }
        return true;
    }

    ~X11Source() override {
#ifdef VC_HAVE_XSHM
        release_shm();
#endif
        if (redirected_ && extras().unredirect_window) extras().unredirect_window(x_.d, (::Window)target_.window, 0);
    }

    bool poll(Image& out) override {
        Rect area = target_.area;
        if (target_.kind == Target::Kind::Window) {
            bool viewable = false;
            if (!window_rect(x_, (::Window)target_.window, area, &viewable)) { gone_ = true; return false; }
            if (!viewable) return false;  // minimized: the last picture stays
        }
        if (!(redirected_ && grab_window(area, out)) && !grab_root(area, out)) return false;
        if (cursor_) draw_cursor(area, out);
        return true;
    }

    bool gone() override { return gone_; }

private:
    bool grab_window(const Rect& area, Image& out) {
        g_x_errors = 0;
        const Pixmap pixmap = extras().name_window_pixmap(x_.d, (::Window)target_.window);
        XSync(x_.d, False);
        if (!pixmap || g_x_errors) return false;
        XImage* img = XGetImage(x_.d, pixmap, 0, 0, (unsigned)area.w, (unsigned)area.h, AllPlanes, ZPixmap);
        const bool ok = to_bgra(img, out);
        if (img) XDestroyImage(img);
        XFreePixmap(x_.d, pixmap);
        return ok;
    }

    // What the screen shows in `area`; the parts outside the screen stay black.
    bool grab_root(const Rect& area, Image& out) {
        XWindowAttributes root{};
        if (!XGetWindowAttributes(x_.d, x_.root(), &root)) return false;
        const int left = std::max(area.x, 0), top = std::max(area.y, 0);
        const int right = std::min(area.x + area.w, root.width), bottom = std::min(area.y + area.h, root.height);
        if (right <= left || bottom <= top) return false;
        Image part;
        if (!read_root(root, left, top, right - left, bottom - top, part)) return false;
        if (part.width == area.w && part.height == area.h) {
            out = std::move(part);
            return true;
        }
        out.width = area.w;
        out.height = area.h;
        out.bgra.assign((size_t)area.w * area.h * 4, 0);
        for (int y = 0; y < part.height; ++y)
            std::memcpy(&out.bgra[((size_t)(y + top - area.y) * area.w + (left - area.x)) * 4],
                        &part.bgra[(size_t)y * part.width * 4], (size_t)part.width * 4);
        return true;
    }

    bool read_root(const XWindowAttributes& root, int x, int y, int w, int h, Image& out) {
#ifdef VC_HAVE_XSHM
        if (!shm_failed_ && (!shm_ || shm_->width != w || shm_->height != h)) {
            release_shm();
            make_shm(root, w, h);
        }
        if (shm_) {
            g_x_errors = 0;
            if (XShmGetImage(x_.d, x_.root(), shm_, x, y, AllPlanes) && !g_x_errors) return to_bgra(shm_, out);
            release_shm();
            shm_failed_ = true;
        }
#endif
        XImage* img = XGetImage(x_.d, x_.root(), x, y, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
        const bool ok = to_bgra(img, out);
        if (img) XDestroyImage(img);
        return ok;
    }

#ifdef VC_HAVE_XSHM
    // Shared memory saves a copy of every frame through the socket; without it (remote display) XGetImage works too.
    void make_shm(const XWindowAttributes& root, int w, int h) {
        if (!XShmQueryExtension(x_.d)) { shm_failed_ = true; return; }
        XImage* img = XShmCreateImage(x_.d, root.visual, (unsigned)root.depth, ZPixmap, nullptr, &info_, (unsigned)w, (unsigned)h);
        if (!img) { shm_failed_ = true; return; }
        info_.shmid = shmget(IPC_PRIVATE, (size_t)img->bytes_per_line * img->height, IPC_CREAT | 0600);
        info_.shmaddr = img->data = info_.shmid < 0 ? nullptr : static_cast<char*>(shmat(info_.shmid, nullptr, 0));
        info_.readOnly = False;
        g_x_errors = 0;
        const bool attached = info_.shmaddr && info_.shmaddr != (char*)-1 && XShmAttach(x_.d, &info_);
        XSync(x_.d, False);
        if (info_.shmid >= 0) shmctl(info_.shmid, IPC_RMID, nullptr);  // freed when the last user detaches
        if (!attached || g_x_errors) {
            if (info_.shmaddr && info_.shmaddr != (char*)-1) shmdt(info_.shmaddr);
            img->data = nullptr;
            XDestroyImage(img);
            shm_failed_ = true;
            return;
        }
        shm_ = img;
    }

    void release_shm() {
        if (!shm_) return;
        XShmDetach(x_.d, &info_);
        XSync(x_.d, False);
        shmdt(info_.shmaddr);
        shm_->data = nullptr;
        XDestroyImage(shm_);
        shm_ = nullptr;
    }

    XShmSegmentInfo info_{};
    XImage* shm_ = nullptr;
    bool shm_failed_ = false;
#endif

    void draw_cursor(const Rect& area, Image& out) {
        if (!extras().cursor_image) return;
        CursorImage* c = extras().cursor_image(x_.d);
        if (!c) return;
        const int left = c->x - c->xhot - area.x, top = c->y - c->yhot - area.y;
        for (int y = 0; y < c->height; ++y) {
            if (top + y < 0 || top + y >= out.height) continue;
            for (int x = 0; x < c->width; ++x) {
                if (left + x < 0 || left + x >= out.width) continue;
                const unsigned long argb = c->pixels[(size_t)y * c->width + x];  // premultiplied
                const unsigned a = (argb >> 24) & 0xff;
                unsigned char* d = &out.bgra[((size_t)(top + y) * out.width + left + x) * 4];
                for (int i = 0; i < 3; ++i)
                    d[i] = (unsigned char)std::min(255u, (unsigned)((argb >> (8 * i)) & 0xff) + d[i] * (255 - a) / 255);
            }
        }
        XFree(c);
    }

    X x_;
    Target target_;
    bool cursor_ = true, redirected_ = false, gone_ = false;
};

#endif  // VC_HAVE_X11

}  // namespace

std::unique_ptr<AudioStream> open_system_audio(std::string& error) {
    auto s = std::make_unique<Loopback>();
    if (!s->open()) {
        error = "system audio (no PulseAudio or PipeWire monitor)";
        return nullptr;
    }
    return s;
}

bool available(bool recording, std::string& error) {
    if (wayland()) return portal_available(recording, error);
#ifdef VC_HAVE_X11
    if (env("DISPLAY").empty()) {
        error = "there is no graphical session";
        return false;
    }
    return true;
#else
    (void)recording;
    error = "this build has no X11 support";
    return false;
#endif
}

bool uses_system_picker() { return wayland(); }

std::vector<Monitor> monitors() {
    std::vector<Monitor> out;
#ifdef VC_HAVE_X11
    X x;
    if (!x.d) return out;
    if (extras().get_monitors) {
        int n = 0;
        if (RandrMonitor* m = extras().get_monitors(x.d, x.root(), True, &n)) {
            for (int i = 0; i < n; ++i)
                out.push_back({{m[i].x, m[i].y, m[i].width, m[i].height}, m[i].primary != 0, (uint32_t)i});
            if (extras().free_monitors) extras().free_monitors(m);
        }
    }
    XWindowAttributes a{};
    if (out.empty() && XGetWindowAttributes(x.d, x.root(), &a)) out.push_back({{0, 0, a.width, a.height}, true, 0});
#endif
    return out;
}

bool active_window(Window& out) {
#ifdef VC_HAVE_X11
    if (wayland()) return false;
    X x;
    if (!x.d) return false;
    const auto v = property(x, x.root(), "_NET_ACTIVE_WINDOW");
    ::Window w = v.empty() ? 0 : (::Window)v[0];
    if (!w) {  // no window manager that says: what has the keyboard
        int revert = 0;
        XGetInputFocus(x.d, &w, &revert);
        if (w <= PointerRoot || w == x.root()) return false;
    }
    return describe(x, w, out);
#else
    (void)out;
    return false;
#endif
}

std::vector<Window> windows() {
    std::vector<Window> out;
#ifdef VC_HAVE_X11
    X x;
    if (!x.d) return out;
    auto ids = property(x, x.root(), "_NET_CLIENT_LIST");
    if (ids.empty()) {
        ::Window root = 0, parent = 0, *children = nullptr;
        unsigned n = 0;
        if (XQueryTree(x.d, x.root(), &root, &parent, &children, &n) && children) {
            ids.assign(children, children + n);
            XFree(children);
        }
    }
    for (unsigned long id : ids) {
        Window w;
        if (describe(x, (::Window)id, w) && !w.title.empty()) out.push_back(std::move(w));
    }
#endif
    return out;
}

Source open_source(const Target& t, const SourceOptions& o) {
    if (wayland()) return portal_source(t, o);
    Source s;
#ifdef VC_HAVE_X11
    auto frames = std::make_unique<X11Source>(t, o.cursor);
    if (!frames->open(s.error)) return s;
    s.frames = std::move(frames);
    if (o.system_audio) s.system_audio = open_system_audio(s.note);
#else
    s.error = "this build has no X11 support";
#endif
    return s;
}

bool grab_still(const Target& t, Image& out, std::string& error, const std::atomic<bool>* cancel) {
    // A window or region can only be picked in the desktop's own screenshot dialog.
    if (wayland()) return portal_screenshot(t.kind != Target::Kind::Monitor, out, error, cancel);
    SourceOptions o;
    o.cursor = false;
    Source s = open_source(t, o);
    if (s.frames && s.frames->poll(out)) return true;
    error = s.error.empty() ? "the screen could not be read" : s.error;
    return false;
}

std::string parse_user_dir(const std::string& config, const std::string& key, const std::string& home) {
    std::istringstream in(config);
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.rfind(key + "=\"", 0) != 0 || line.back() != '"' || line.size() < key.size() + 3) continue;
        std::string v = line.substr(key.size() + 2, line.size() - key.size() - 3);
        if (v.rfind("$HOME", 0) == 0) v = home + v.substr(5);
        while (v.size() > 1 && v.back() == '/') v.pop_back();
        // "$HOME/" (the folder was removed) means there is none.
        return v.empty() || v[0] != '/' || v == home ? std::string() : v;
    }
    return {};
}

std::filesystem::path user_dir(bool video) {
    const std::string home = env("HOME");
    std::string config_home = env("XDG_CONFIG_HOME");
    if (config_home.empty()) config_home = home + "/.config";
    std::string text;
    read_text_file(std::filesystem::path(config_home) / "user-dirs.dirs", text);
    const std::string dir = parse_user_dir(text, video ? "XDG_VIDEOS_DIR" : "XDG_PICTURES_DIR", home);
    if (!dir.empty()) return dir;
    return home.empty() ? std::filesystem::path() : std::filesystem::path(home) / (video ? "Videos" : "Pictures");
}

bool open_file(const std::filesystem::path& p, std::string& error) {
#ifdef VC_HAVE_GIO
    GError* e = nullptr;
    gchar* uri = g_filename_to_uri(p.c_str(), nullptr, &e);
    const bool ok = uri && g_app_info_launch_default_for_uri(uri, nullptr, &e);
    if (e) {
        error = e->message;
        g_error_free(e);
    }
    g_free(uri);
    return ok;
#else
    (void)p;
    error = "this build cannot open files";
    return false;
#endif
}

bool copy_png(const std::vector<unsigned char>&) { return false; }  // the clipboard needs a window: the Qt app does it

}  // namespace vc::capture::posix
