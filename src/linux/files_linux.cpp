// Linux side of the file tools (tools/file_platform.h): the trash and "open with the default app" through GIO, and the
// clipboard spoken directly to the X server. No helper programs, except wl-clipboard on Wayland where no library the app
// already has can reach the clipboard from the background.
#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>
#include <poll.h>
#include <sys/stat.h>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <future>
#include <memory>
#include <thread>

#ifdef VC_HAVE_X11
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#endif

#include "posix/tools_unix_common.h"
#include "tools/file_platform.h"
#include "util.h"

namespace vc::tools::fileplatform {
namespace fs = std::filesystem;

std::string recycle(const std::vector<fs::path>& paths) {
    size_t done = 0;
    for (const auto& p : paths) {
        GFile* file = g_file_new_for_path(p.c_str());
        GError* error = nullptr;
        const bool ok = g_file_trash(file, nullptr, &error);  // fails where there is no trash; never deletes for good
        g_object_unref(file);
        if (!ok) {
            const std::string why = error ? error->message : "unknown error";
            g_clear_error(&error);
            return "Error: " + p.string() + " cannot go to the Trash (" + why + "), so it was not deleted" +
                   (done ? "; " + std::to_string(done) + " item(s) before it were moved there" : std::string());
        }
        ++done;
    }
    return "Moved " + std::to_string(done) + " item(s) to the Trash";
}

namespace {

// A program the user confirmed: the file itself starts with "#!" or is a binary, and is marked as runnable.
bool is_program(const fs::path& p) {
    struct stat st{};
    if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || !(st.st_mode & S_IXUSR)) return false;
    char head[4] = {};
    std::ifstream(p, std::ios::binary).read(head, 4);
    return (head[0] == '#' && head[1] == '!') || (head[0] == 0x7f && head[1] == 'E' && head[2] == 'L' && head[3] == 'F');
}

}  // namespace

bool open_item(const fs::path& p) {
    GError* error = nullptr;
    bool ok = false;
    if (to_lower(p.extension().string()) == ".desktop") {
        if (GDesktopAppInfo* app = g_desktop_app_info_new_from_filename(p.c_str())) {
            ok = g_app_info_launch(G_APP_INFO(app), nullptr, nullptr, &error);
            g_object_unref(app);
        }
    } else if (is_program(p)) {
        std::string program = p.string(), folder = p.parent_path().string();
        char* argv[] = {program.data(), nullptr};
        ok = g_spawn_async(folder.c_str(), argv, nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, &error);
    } else if (char* uri = g_filename_to_uri(p.c_str(), nullptr, &error)) {
        ok = g_app_info_launch_default_for_uri(uri, nullptr, &error);
        g_free(uri);
    }
    if (error) log("open_path: %s", error->message);
    g_clear_error(&error);
    return ok;
}

// ---- clipboard ------------------------------------------------------------------------------------------------
namespace {

#ifdef VC_HAVE_X11
constexpr size_t kMaxRead = 64 * 1024;

struct X11 {
    Display* d = nullptr;
    Window w = 0;
    Atom clipboard = 0, utf8 = 0, targets = 0, incr = 0, property = 0, plain = 0;
    X11() {
        // A program asking for the clipboard may close its window before the answer; the default handler would exit.
        static const bool quiet = (XSetErrorHandler([](Display*, XErrorEvent*) { return 0; }), true);
        (void)quiet;
        d = XOpenDisplay(nullptr);
        if (!d) return;
        w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
        clipboard = XInternAtom(d, "CLIPBOARD", False);
        utf8 = XInternAtom(d, "UTF8_STRING", False);
        targets = XInternAtom(d, "TARGETS", False);
        incr = XInternAtom(d, "INCR", False);
        property = XInternAtom(d, "VC_CLIPBOARD", False);
        plain = XInternAtom(d, "text/plain;charset=utf-8", False);
    }
    ~X11() {
        if (d) XCloseDisplay(d);
    }
    X11(const X11&) = delete;
    X11& operator=(const X11&) = delete;

    // The next event, or false once `until` has passed.
    bool next(XEvent& e, std::chrono::steady_clock::time_point until) {
        while (!XPending(d)) {
            if (std::chrono::steady_clock::now() > until) return false;
            pollfd fd{ConnectionNumber(d), POLLIN, 0};
            poll(&fd, 1, 50);
        }
        XNextEvent(d, &e);
        return true;
    }

    // Reads and removes our property, appending text to `out`. Returns its type (None if it is missing).
    Atom take(std::string& out, size_t& got) {
        Atom type = None;
        int format = 0;
        unsigned long items = 0, left = 0;
        unsigned char* data = nullptr;
        got = 0;
        if (XGetWindowProperty(d, w, property, 0, kMaxRead / 4, True, AnyPropertyType, &type, &format, &items, &left, &data) != Success)
            return None;
        if (data && format == 8) {
            got = items;
            out.append(reinterpret_cast<char*>(data), items);
        }
        if (data) XFree(data);
        if (left) XDeleteProperty(d, w, property);
        return type;
    }
};

bool x11_read(std::string& text, std::string& error) {
    X11 x;
    if (!x.d) { error = "Error: no display to read the clipboard from"; return false; }
    if (XGetSelectionOwner(x.d, x.clipboard) == None) return true;
    XSelectInput(x.d, x.w, PropertyChangeMask);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    for (const Atom wanted : {x.utf8, XA_STRING}) {
        XConvertSelection(x.d, x.clipboard, wanted, x.property, x.w, CurrentTime);
        XEvent e;
        do {
            if (!x.next(e, until)) { error = "Error: could not read the clipboard"; return false; }
        } while (e.type != SelectionNotify);
        if (e.xselection.property == None) continue;  // not offered in this form
        size_t got = 0;
        if (x.take(text, got) != x.incr) return true;
        text.clear();  // large texts arrive in pieces, ending with an empty one
        while (text.size() < kMaxRead) {
            if (!x.next(e, until)) break;
            if (e.type != PropertyNotify || e.xproperty.atom != x.property || e.xproperty.state != PropertyNewValue) continue;
            x.take(text, got);
            if (got == 0) break;
        }
        return true;
    }
    return true;  // something that is not text
}

// Whoever owns an X selection answers for it, so this thread stays until something else is copied.
void serve(std::string text, std::shared_ptr<std::promise<bool>> ready) {
    X11 x;
    if (!x.d) { ready->set_value(false); return; }
    XSetSelectionOwner(x.d, x.clipboard, x.w, CurrentTime);
    const bool mine = XGetSelectionOwner(x.d, x.clipboard) == x.w;
    ready->set_value(mine);
    if (!mine) return;
    for (;;) {
        XEvent e;
        XNextEvent(x.d, &e);
        if (e.type == SelectionClear) return;
        if (e.type != SelectionRequest) continue;
        const XSelectionRequestEvent& ask = e.xselectionrequest;
        XEvent answer{};
        answer.xselection.type = SelectionNotify;
        answer.xselection.requestor = ask.requestor;
        answer.xselection.selection = ask.selection;
        answer.xselection.target = ask.target;
        answer.xselection.time = ask.time;
        const Atom property = ask.property != None ? ask.property : ask.target;
        const bool fits = text.size() < static_cast<size_t>(XMaxRequestSize(x.d)) * 3;
        if (ask.target == x.targets) {
            const Atom offered[] = {x.targets, x.utf8, x.plain, XA_STRING};
            XChangeProperty(x.d, ask.requestor, property, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(offered), 4);
            answer.xselection.property = property;
        } else if (fits && (ask.target == x.utf8 || ask.target == x.plain || ask.target == XA_STRING)) {
            XChangeProperty(x.d, ask.requestor, property, ask.target, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(text.data()), static_cast<int>(text.size()));
            answer.xselection.property = property;
        }
        XSendEvent(x.d, ask.requestor, False, 0, &answer);
        XFlush(x.d);
    }
}

bool x11_write(const std::string& text, std::string& error) {
    auto ready = std::make_shared<std::promise<bool>>();
    auto result = ready->get_future();
    std::thread(serve, text, ready).detach();
    if (result.get()) return true;
    error = "Error: could not write the clipboard";
    return false;
}
#endif

bool wayland_with(const char* tool) {
    return uniximpl::current_session() == uniximpl::Session::WaylandDesktop && uniximpl::command_on_path(tool);
}

}  // namespace

bool read_clipboard(std::string& text, std::string& error) {
    if (wayland_with("wl-paste")) {
        const auto r = uniximpl::run(uniximpl::build_clipboard_get(uniximpl::ClipboardBackend::Wl));
        if (r.ok()) text = r.output;  // it fails when there is no text
        return true;
    }
#ifdef VC_HAVE_X11
    if (std::getenv("DISPLAY")) return x11_read(text, error);
#endif
    error = "Error: cannot reach the clipboard here (on Wayland, install wl-clipboard)";
    return false;
}

bool write_clipboard(const std::string& text, std::string& error) {
    if (wayland_with("wl-copy")) {
        if (uniximpl::run(uniximpl::build_clipboard_set(uniximpl::ClipboardBackend::Wl), text, 8000).ok()) return true;
        error = "Error: could not write the clipboard";
        return false;
    }
#ifdef VC_HAVE_X11
    if (std::getenv("DISPLAY")) return x11_write(text, error);
#endif
    error = "Error: cannot reach the clipboard here (on Wayland, install wl-clipboard)";
    return false;
}

}  // namespace vc::tools::fileplatform
