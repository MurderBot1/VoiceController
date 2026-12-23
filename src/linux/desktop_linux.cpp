// The Linux implementation of posix/desktop.h: X11 (EWMH / XTest / XInput2) for windows and input, AT-SPI for the
// controls inside them, and on Wayland the RemoteDesktop portal for keys. Wayland lets no program list, move or close
// other programs' native windows: those are seen through AT-SPI only (list, read, focus where the app allows it).
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>

#include "linux/desktop_atspi.h"
#include "linux/desktop_portal.h"
#include "linux/desktop_x11.h"
#include "platform/detached.h"
#include "posix/desktop.h"
#include "util.h"

#ifdef VC_HAVE_GIO
#include <gio/gio.h>
#endif

namespace vc::desk {
namespace {
namespace fs = std::filesystem;
using namespace tools::uniximpl;

std::string env_str(const char* k) {
    const char* v = std::getenv(k);
    return v ? std::string(v) : std::string();
}

bool wayland() { return current_session() == Session::WaylandDesktop; }

constexpr const char* kWaylandWindow = "Wayland does not let other programs change that window (it is not an X11 window).";

// ---- starting applications ----------------------------------------------------------------------------------------
std::vector<std::string> collect_desktop_files() {
    std::vector<std::string> dirs, files;
    auto push_data = [&](const std::string& data_dir) {
        if (data_dir.empty()) return;
        dirs.push_back(data_dir + "/applications");
        dirs.push_back(data_dir + "/flatpak/exports/share/applications");
    };
    std::string xdg_home = env_str("XDG_DATA_HOME");
    push_data(xdg_home.empty() ? env_str("HOME") + "/.local/share" : xdg_home);
    std::string xdg_dirs = env_str("XDG_DATA_DIRS");
    if (xdg_dirs.empty()) xdg_dirs = "/usr/local/share:/usr/share";
    std::stringstream ss(xdg_dirs);
    std::string d;
    while (std::getline(ss, d, ':')) push_data(d);
    for (auto& dir : dirs) {
        std::error_code ec;
        for (auto it = fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
             it != fs::directory_iterator(); it.increment(ec)) {
            if (ec) break;
            std::error_code ec2;
            if (it->is_regular_file(ec2) && to_lower(it->path().extension().string()) == ".desktop")
                files.push_back(it->path().string());
        }
    }
    return files;
}

std::string path_env() {
    std::string p = env_str("PATH");
    return p.empty() ? "/usr/local/bin:/usr/bin:/bin" : p;
}

// Starts argv[0] (looked up on PATH) on its own, without a shell.
bool start(std::vector<std::string> argv) {
    if (argv.empty()) return false;
    if (argv[0].find('/') == std::string::npos) argv[0] = find_in_path(argv[0], path_env());
    std::string error;
    return !argv[0].empty() && platform::launch_detached(argv, env_str("HOME"), error);
}

std::vector<std::string> desktop_exec_from_file(const std::string& path) {
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("Exec=", 0) != 0) continue;
        auto tokens = split_desktop_exec(line.substr(5));
        size_t i = 0;  // skip a leading "env" and VAR=VALUE prefixes
        if (i < tokens.size() && tokens[i] == "env") ++i;
        while (i < tokens.size() && tokens[i].find('=') != std::string::npos) ++i;
        return {tokens.begin() + i, tokens.end()};
    }
    return {};
}

#ifdef VC_HAVE_GIO
// The desktop's own application list, matched by the name shown in the menu (like the Windows Start Menu search).
bool launch_app_info(const std::string& name) {
    const std::string q = to_lower(name);
    GList* all = g_app_info_get_all();
    GAppInfo* best = nullptr;
    size_t best_len = SIZE_MAX;
    for (GList* l = all; l; l = l->next) {
        auto* info = static_cast<GAppInfo*>(l->data);
        if (!g_app_info_should_show(info)) continue;
        const char* shown = g_app_info_get_display_name(info);
        std::string n = to_lower(shown ? shown : "");
        if (n.find(q) == std::string::npos || n.find("uninstall") != std::string::npos || n.size() >= best_len) continue;
        best = info;
        best_len = n.size();
    }
    bool ok = best && g_app_info_launch(best, nullptr, nullptr, nullptr);
    g_list_free_full(all, g_object_unref);
    return ok;
}
#endif

class LinuxDesktop : public Desktop {
public:
    std::vector<Window> windows(std::string* err) override {
        std::string x_err;
        std::vector<Window> out = x11::windows(&x_err);
        if (!wayland()) {
            if (out.empty() && err) *err = x_err;
            return out;
        }
        // Native Wayland windows are only known to accessibility.
        std::string a_err;
        if (atspi::ready(&a_err))
            for (auto& f : atspi::frames()) {
                if (std::any_of(out.begin(), out.end(), [&](const Window& w) { return w.pid == f.pid; })) continue;
                Window w = from_frame(f);
                if (w.title.empty()) continue;
                if (f.active) out.insert(out.begin(), std::move(w));
                else out.push_back(std::move(w));
            }
        if (out.empty() && err)
            *err = a_err.empty() ? "Wayland does not show other programs' windows, and none is visible through accessibility"
                                 : a_err;
        return out;
    }

    bool front(Window* out) override {
        std::string err;
        auto ws = windows(&err);
        if (wayland() && atspi::ready(&err))
            for (auto& f : atspi::frames()) {
                if (!f.active) continue;
                for (auto& w : ws)
                    if (w.pid == f.pid) {
                        *out = w;
                        return true;
                    }
                *out = from_frame(f);
                return true;
            }
        const std::uint64_t id = x11::active();
        for (auto& w : ws)
            if (id && w.id == id) {
                *out = w;
                return true;
            }
        return false;
    }

    bool activate(const Window& w, std::string* err) override {
        if (w.manageable) return x11::activate(w.id, err);
        if (auto* ref = static_cast<atspi::Ref*>(w.native.get()); ref && atspi::grab_focus(*ref)) return true;
        *err = kWaylandWindow;
        return false;
    }
    bool minimize(const Window& w, std::string* err) override {
        if (!w.manageable) return refuse(err);
        return x11::minimize(w.id, err);
    }
    bool maximize(const Window& w, std::string* err) override {
        if (!w.manageable) return refuse(err);
        return x11::maximize(w.id, true, err);
    }
    bool restore(const Window& w, std::string* err) override {
        if (!w.manageable) return refuse(err);
        return x11::maximize(w.id, false, err) && x11::activate(w.id, err);
    }
    bool close(const Window& w, std::string* err) override {
        if (!w.manageable) return refuse(err);
        return x11::close(w.id, err);
    }
    bool place(const Window& w, const Box& frame, std::string* err) override {
        if (!w.manageable) return refuse(err);
        return x11::place(w.id, frame, err);
    }
    std::vector<Monitor> monitors() override { return x11::monitors(); }

    bool launch(const std::string& name) override {
#ifdef VC_HAVE_GIO
        if (launch_app_info(name)) return true;
#endif
        const std::string lower = to_lower(name);
        std::string slug = lower;
        std::replace(slug.begin(), slug.end(), ' ', '-');
        if (std::string file = desktop_file_for(name, collect_desktop_files()); !file.empty())
            if (start(desktop_exec_from_file(file))) return true;
        for (auto& cand : {lower, slug, name})
            if (!cand.empty() && cand[0] != '-' && cand.find('/') == std::string::npos && start({cand})) return true;
        return false;
    }

    bool accessibility(std::string* err) override { return atspi::ready(err); }
    std::vector<Element> elements(const Window& w) override {
        atspi::Ref ref;
        return frame_of(w, &ref) ? atspi::elements(ref) : std::vector<Element>{};
    }
    std::string static_text(const Window& w, size_t max) override {
        atspi::Ref ref;
        return frame_of(w, &ref) ? atspi::static_text(ref, max) : std::string();
    }
    bool focused(Element* out) override {
        Window w;
        atspi::Ref ref;
        return front(&w) && frame_of(w, &ref) && atspi::focused(ref, out);
    }
    bool element_at(int x, int y, Element* out, Window* owner) override {
        // Screen coordinates of other programs only mean something on X11.
        std::string err;
        for (auto& w : windows(&err)) {
            const Box& f = w.frame;
            if (w.minimized || !w.manageable || x < f.x || y < f.y || x >= f.x + f.w || y >= f.y + f.h) continue;
            if (!x11::owns_point(w.pid, x, y)) continue;
            atspi::Ref ref;
            if (!frame_of(w, &ref)) return false;
            *owner = w;
            return atspi::element_at(ref, x, y, out);
        }
        return false;
    }
    std::string value(const Element& e) override { return atspi::value(e); }
    bool alive(const Element& e) override { return atspi::alive(e); }
    bool press(const Element& e) override { return atspi::press(e); }
    bool focus_element(const Element& e) override { return atspi::focus(e); }

    bool owns_point(const Window& w, int x, int y) override { return w.manageable && x11::owns_point(w.pid, x, y); }
    bool click(int x, int y, MouseButton b, int count, std::string* err) override {
        if (wayland() && !front_is_x11()) return refuse_pointer(err);
        return x11::click(x, y, b, count, err);
    }
    bool drag(int x0, int y0, int x1, int y1, const StillOk& still_ok, std::string* err) override {
        if (wayland() && !front_is_x11()) return refuse_pointer(err);
        return x11::drag(x0, y0, x1, y1, still_ok, err);
    }
    std::string key(const Hotkey& h) override { return wayland() ? portal::key(h) : x11::key(h); }
    std::string type(const std::string& utf8, const StillOk& still_ok) override {
        return wayland() ? portal::type(utf8, still_ok) : x11::type(utf8, still_ok);
    }
    std::string scroll(const ScrollSpec& s) override { return wayland() ? portal::scroll(s) : x11::scroll(s); }

private:
    static bool refuse(std::string* err) {
        *err = kWaylandWindow;
        return false;
    }
    static bool refuse_pointer(std::string* err) {
        *err = "Wayland does not let programs click at screen positions in other programs.";
        return false;
    }
    bool front_is_x11() {
        Window w;
        return front(&w) && w.manageable;
    }

    static Window from_frame(const atspi::Frame& f) {
        Window w;
        w.id = std::hash<std::string>{}(f.ref.bus + f.ref.path) | (1ull << 63);
        w.pid = f.pid;
        std::ifstream comm("/proc/" + std::to_string(f.pid) + "/comm");
        std::getline(comm, w.process);
        if (w.process.empty()) w.process = to_lower(f.app);
        w.title = f.title;
        w.window_class = f.app;
        w.dialog = f.dialog;
        w.own = f.pid == getpid();
        struct stat st{};
        w.protected_ = f.pid > 0 && stat(("/proc/" + std::to_string(f.pid)).c_str(), &st) == 0 && st.st_uid != getuid();
        w.manageable = false;
        w.native = std::make_shared<atspi::Ref>(f.ref);
        return w;
    }

    // The accessibility frame that belongs to a window.
    static bool frame_of(const Window& w, atspi::Ref* out) {
        if (!w.manageable && w.native) {
            *out = *static_cast<atspi::Ref*>(w.native.get());
            return true;
        }
        std::string err;
        if (!atspi::ready(&err)) return false;
        int best = -1;
        for (auto& f : atspi::frames()) {
            if (f.pid != w.pid) continue;
            int score = (f.title == w.title ? 2 : 0) + (f.active ? 1 : 0);
            if (score > best) {
                best = score;
                *out = f.ref;
            }
        }
        return best >= 0;
    }
};

}  // namespace

std::unique_ptr<Desktop> make_platform_desktop() { return std::make_unique<LinuxDesktop>(); }

std::function<void()> observe_input(std::function<void(const InputEvent&)> sink, std::string* err) {
    if (wayland()) {
        *err = "Wayland does not let programs see what you click and type, so watching needs an X11 session.";
        return {};
    }
    return x11::observe(std::move(sink), err);
}

}  // namespace vc::desk
