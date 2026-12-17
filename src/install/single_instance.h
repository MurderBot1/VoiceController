#pragma once
// POSIX single-instance handshake for macOS/Linux (Windows uses the named mutex in src/main.cpp): an advisory
// lock file (flock) in the runtime directory owned by the primary process, plus a Unix-domain socket where a
// second launch asks the primary to show its window/Settings. Not compiled on Windows.
#include <filesystem>
#include <functional>
#include <string>

namespace vc::install {

class SingleInstance {
public:
    struct Impl;  // implementation detail (src/posix/single_instance_unix.cpp); not part of the API

    SingleInstance();
    ~SingleInstance();
    SingleInstance(const SingleInstance&) = delete;
    SingleInstance& operator=(const SingleInstance&) = delete;

    // Becomes the primary instance: takes the lock and starts a background thread that calls `on_activate`
    // (marshal to the UI thread) whenever another launch runs notify_primary(). Returns false if another process
    // already owns the lock; the object then stays inert and the second launch should call notify_primary().
    // retry_ms > 0 retries briefly (a self-restart may overlap the exiting previous process, like --restarted).
    bool acquire(std::function<void()> on_activate, int retry_ms = 0);

    // Asks the primary instance to show its window/Settings. True when the request was delivered.
    bool notify_primary() const;

    bool is_primary() const;

private:
    Impl* impl_ = nullptr;
};

// $VC_RUNTIME_DIR (tests/sandboxes) -> $XDG_RUNTIME_DIR -> $TMPDIR -> /tmp; files are voicecontroller-<uid>.lock
// and voicecontroller-<uid>.sock.
std::filesystem::path single_instance_lock_path();
std::filesystem::path single_instance_socket_path();

}  // namespace vc::install
