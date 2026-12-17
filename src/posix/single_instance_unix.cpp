// POSIX single instance (macOS/Linux): an advisory flock on a lock file in the runtime directory plus a
// Unix-domain socket so a second launch can ask the primary to show its window/Settings. See
// src/install/single_instance.h and src/install/installer.h (another_instance_running).
#include "install/single_instance.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <utility>

#include "install/installer.h"

namespace vc::install {
namespace fs = std::filesystem;

namespace {

fs::path runtime_dir() {
    for (const char* k : {"VC_RUNTIME_DIR", "XDG_RUNTIME_DIR", "TMPDIR"}) {
        const char* v = std::getenv(k);
        if (v && *v) return fs::path(v);
    }
    return fs::path("/tmp");
}

std::string runtime_file(const char* suffix) {
    return "voicecontroller-" + std::to_string((long)::getuid()) + suffix;
}

// Fills a sockaddr_un; false when the path does not fit sun_path (108 bytes on Linux, 104 on macOS).
bool make_unix_addr(const fs::path& path, sockaddr_un& addr) {
    std::string s = path.string();
    if (s.empty() || s.size() >= sizeof(addr.sun_path)) return false;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, s.c_str(), s.size() + 1);
    return true;
}

// Returns the pid stored in the lock file (0 when unknown).
long read_lock_pid(const fs::path& lock) {
    int fd = ::open(lock.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    char buf[32];
    ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
    ::close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    return ::atol(buf);
}

}  // namespace

struct SingleInstance::Impl {
    int lock_fd = -1;
    int listen_fd = -1;
    int wake_pipe[2] = {-1, -1};
    std::atomic<bool> stop{false};
    std::atomic<bool> primary{false};
    fs::path sock_path;
    std::function<void()> on_activate;
    std::thread thread;

    ~Impl() {
        stop = true;
        if (wake_pipe[1] >= 0) {
            char c = 1;
            (void)!::write(wake_pipe[1], &c, 1);
        }
        if (thread.joinable()) thread.join();
        if (listen_fd >= 0) ::close(listen_fd);
        if (!sock_path.empty()) ::unlink(sock_path.c_str());
        for (int fd : wake_pipe)
            if (fd >= 0) ::close(fd);
        if (lock_fd >= 0) {
            ::flock(lock_fd, LOCK_UN);
            ::close(lock_fd);
        }
    }
};

namespace {

void listen_loop(SingleInstance::Impl* im) {
    while (!im->stop.load()) {
        pollfd fds[2] = {{im->listen_fd, POLLIN, 0}, {im->wake_pipe[0], POLLIN, 0}};
        int n = ::poll(fds, 2, -1);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) continue;
        if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) break;
        if (fds[0].revents & POLLIN) {
            int c = ::accept(im->listen_fd, nullptr, nullptr);
            if (c < 0) continue;
            char buf[64];
            ssize_t r = ::read(c, buf, sizeof(buf));
            ::close(c);
            if (r > 0 && !im->stop.load()) {
                auto cb = im->on_activate;  // copy: the callback may outlive nothing, but keep the read safe
                if (cb) cb();
            }
        }
    }
}

}  // namespace

fs::path single_instance_lock_path() { return runtime_dir() / runtime_file(".lock"); }
fs::path single_instance_socket_path() { return runtime_dir() / runtime_file(".sock"); }

SingleInstance::SingleInstance() = default;
SingleInstance::~SingleInstance() {
    delete impl_;
    impl_ = nullptr;
}

bool SingleInstance::acquire(std::function<void()> on_activate, int retry_ms) {
    if (impl_) return impl_->primary.load();
    auto* im = new Impl();
    impl_ = im;
    auto fail = [&]() {
        delete impl_;
        impl_ = nullptr;
        return false;
    };

    const fs::path lock = single_instance_lock_path();
    std::error_code ec;
    fs::create_directories(lock.parent_path(), ec);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(retry_ms > 0 ? retry_ms : 0);
    for (;;) {
        im->lock_fd = ::open(lock.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (im->lock_fd < 0) return fail();
        if (::flock(im->lock_fd, LOCK_EX | LOCK_NB) == 0) break;
        int e = errno;
        ::close(im->lock_fd);
        im->lock_fd = -1;
        if (e != EWOULDBLOCK && e != EAGAIN) return fail();
        if (retry_ms <= 0 || std::chrono::steady_clock::now() >= deadline) return fail();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    // Record our pid in the lock file so another_instance_running() can tell "us" from "someone else".
    if (::ftruncate(im->lock_fd, 0) == 0) {
        std::string pid = std::to_string((long)::getpid()) + "\n";
        (void)!::write(im->lock_fd, pid.data(), pid.size());
    }
    im->primary = true;

    // Validate path length first so a too-long runtime dir does not leave a socket path that connect() can never use.
    const fs::path sock = single_instance_socket_path();
    sockaddr_un addr{};
    im->listen_fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    bool listening = false;
    if (im->listen_fd >= 0 && make_unix_addr(sock, addr)) {
        ::unlink(sock.c_str());  // stale socket from a crashed previous owner
        if (::bind(im->listen_fd, (sockaddr*)&addr, sizeof(addr)) == 0 && ::listen(im->listen_fd, 8) == 0) {
            ::chmod(sock.c_str(), 0600);
            if (::pipe(im->wake_pipe) == 0) {
                im->sock_path = sock;
                im->on_activate = std::move(on_activate);
                im->thread = std::thread([im] { listen_loop(im); });
                listening = true;
            }
        }
    }
    if (!listening) {
        // Without a listener single-instance still works; the second launch just cannot notify us.
        if (im->listen_fd >= 0) {
            ::close(im->listen_fd);
            im->listen_fd = -1;
        }
        for (int fd : im->wake_pipe)
            if (fd >= 0) ::close(fd);
        im->wake_pipe[0] = im->wake_pipe[1] = -1;
        ::unlink(sock.c_str());
    }
    return true;
}

bool SingleInstance::notify_primary() const {
    sockaddr_un addr{};
    if (!make_unix_addr(single_instance_socket_path(), addr)) return false;
    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    bool ok = ::connect(fd, (sockaddr*)&addr, sizeof(addr)) == 0;
    if (ok) {
        const char msg[] = "show\n";
        ok = ::write(fd, msg, sizeof(msg) - 1) > 0;
    }
    ::close(fd);
    return ok;
}

bool SingleInstance::is_primary() const { return impl_ && impl_->primary.load(); }

bool another_instance_running() {
    const fs::path lock = single_instance_lock_path();
    int fd = ::open(lock.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    if (::flock(fd, LOCK_EX | LOCK_NB) == 0) {
        ::flock(fd, LOCK_UN);
        ::close(fd);
        return false;
    }
    ::close(fd);
    // The lock is held. If this process owns it, we are the primary instance, not "another" one.
    return read_lock_pid(lock) != (long)::getpid();
}

}  // namespace vc::install
