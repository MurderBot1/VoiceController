// Headless tests for the macOS/Linux installer, autostart entries, self-update (staging/rollback/checksum
// verification against a loopback server) and the POSIX single-instance lock + socket. Everything runs in temp
// dirs with HOME / XDG / VC_RUNTIME_DIR / VC_UPDATE_TARGET overrides; the real user profile is never touched.
#ifndef _WIN32

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "install/installer.h"
#include "install/single_instance.h"
#include "net/hash.h"
#include "test.h"
#include "update/updater.h"
#include "util.h"
#include "version.h"

using namespace vc;
namespace fs = std::filesystem;

namespace {

fs::path fresh_dir(const char* name) {
    fs::path d = fs::temp_directory_path() / ("vc_a14_" + std::string(name) + "_" + std::to_string((long)getpid()));
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d, ec);
    return d;
}

void write_file(const fs::path& p, const std::string& s) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream o(p, std::ios::binary | std::ios::trunc);
    o << s;
}

std::string read_file(const fs::path& p) {
    std::string s;
    read_text_file(p, s);
    return s;
}

bool contains(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

struct EnvGuard {
    std::vector<std::pair<std::string, std::string>> saved;
    void set(const std::string& k, const std::string& v) {
        const char* old = std::getenv(k.c_str());
        saved.push_back({k, old ? old : ""});
        setenv(k.c_str(), v.c_str(), 1);
    }
    ~EnvGuard() {
        for (auto& [k, v] : saved) {
            if (v.empty()) unsetenv(k.c_str());
            else setenv(k.c_str(), v.c_str(), 1);
        }
    }
};

template <typename Fn>
bool wait_for(Fn fn, int timeout_ms) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (fn()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return fn();
}

// Minimal loopback HTTP server: the libcurl client only needs plain HTTP on 127.0.0.1.
struct MiniServer {
    int fd = -1;
    int port = 0;
    std::atomic<bool> stop{false};
    std::thread th;
    MiniServer(int max_requests, std::function<std::string(const std::string&)> handler) {
        fd = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        bind(fd, (sockaddr*)&a, sizeof(a));
        socklen_t len = sizeof(a);
        getsockname(fd, (sockaddr*)&a, &len);
        port = ntohs(a.sin_port);
        listen(fd, 8);
        th = std::thread([this, max_requests, handler] {
            int handled = 0;
            while (!stop.load() && handled < max_requests) {
                pollfd p{fd, POLLIN, 0};
                if (poll(&p, 1, 100) <= 0) continue;
                int c = accept(fd, nullptr, nullptr);
                if (c < 0) continue;
                std::string req;
                char buf[4096];
                while (req.find("\r\n\r\n") == std::string::npos) {
                    pollfd cp{c, POLLIN, 0};
                    if (poll(&cp, 1, 3000) <= 0) break;
                    ssize_t n = read(c, buf, sizeof(buf));
                    if (n <= 0) break;
                    req.append(buf, (size_t)n);
                }
                std::string resp = handler(req);
                size_t off = 0;
                while (off < resp.size()) {
                    ssize_t w = write(c, resp.data() + off, resp.size() - off);
                    if (w <= 0) break;
                    off += (size_t)w;
                }
                close(c);
                ++handled;
            }
        });
    }
    ~MiniServer() {
        stop = true;
        if (th.joinable()) th.join();
        close(fd);
    }
    std::string url(const std::string& path) const { return "http://127.0.0.1:" + std::to_string(port) + path; }
};

std::string reply(int code, const std::string& body) {
    return "HTTP/1.1 " + std::to_string(code) + " X\r\nContent-Length: " + std::to_string(body.size()) +
           "\r\nConnection: close\r\n\r\n" + body;
}

}  // namespace

// ------------------------------------------------------------------------------------------ autostart / desktop files

TEST(unix_desktop_entry_and_plist_contents) {
    CHECK(install::desktop_entry_quote("/opt/Voice Controller/VoiceController.AppImage") ==
          "\"/opt/Voice Controller/VoiceController.AppImage\"");
    CHECK(install::desktop_entry_quote("/a/$HOME/`x`/\"q\"/back\\slash") ==
          "\"/a/\\$HOME/\\`x\\`/\\\"q\\\"/back\\\\slash\"");
    CHECK(install::desktop_entry_quote("/100%/app") == "\"/100%%/app\"");

    const std::string exec = "/home/a/Apps/Voice Controller/VoiceController-linux-x86_64.AppImage";
    std::string autostart = install::linux_autostart_desktop(exec);
    CHECK(autostart.rfind("[Desktop Entry]\n", 0) == 0);
    CHECK(contains(autostart, "Type=Application\n"));
    CHECK(contains(autostart, "Name=VoiceController\n"));
    CHECK(contains(autostart, "Exec=\"/home/a/Apps/Voice Controller/VoiceController-linux-x86_64.AppImage\" --autostart\n"));
    CHECK(contains(autostart, "X-GNOME-Autostart-enabled=true\n"));
    CHECK(contains(autostart, "Terminal=false\n"));

    std::string launcher = install::linux_launcher_desktop(exec);
    CHECK(launcher.rfind("[Desktop Entry]\n", 0) == 0);
    CHECK(contains(launcher, "Exec=\"/home/a/Apps/Voice Controller/VoiceController-linux-x86_64.AppImage\"\n"));
    CHECK(!contains(launcher, "--autostart"));
    CHECK(contains(launcher, "Categories=AudioVideo;Utility;\n"));
    CHECK(contains(launcher, "Icon=voicecontroller\n"));
    CHECK(contains(launcher, "StartupWMClass=voicecontroller\n"));

    const std::string mac_exec = "/Users/a b/Applications/VoiceController.app/Contents/MacOS/voicecontroller";
    std::string plist = install::macos_launch_agent_plist(mac_exec);
    CHECK(plist.rfind("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", 0) == 0);
    CHECK(contains(plist, "<key>Label</key>\n  <string>com.murderbot1.voicecontroller</string>"));
    CHECK(contains(plist, "<key>ProgramArguments</key>"));
    CHECK(contains(plist, "<string>" + mac_exec + "</string>"));
    CHECK(contains(plist, "<string>--autostart</string>"));
    CHECK(contains(plist, "<key>RunAtLoad</key>\n  <true/>"));
    CHECK(contains(plist, "</plist>\n"));
    std::string escaped = install::macos_launch_agent_plist("/Users/a&b/<App>/voicecontroller");
    CHECK(contains(escaped, "<string>/Users/a&amp;b/&lt;App&gt;/voicecontroller</string>"));
    CHECK(!contains(escaped, "<string>/Users/a&b/"));
}

TEST(unix_autostart_paths_and_files_in_temp_home) {
    CHECK(install::linux_autostart_path("/home/a", "") == fs::path("/home/a/.config/autostart/voicecontroller.desktop"));
    CHECK(install::linux_autostart_path("/home/a", "/xdg/cfg") == fs::path("/xdg/cfg/autostart/voicecontroller.desktop"));
    CHECK(install::linux_launcher_path("/home/a", "") ==
          fs::path("/home/a/.local/share/applications/voicecontroller.desktop"));
    CHECK(install::linux_launcher_path("/home/a", "/xdg/data") == fs::path("/xdg/data/applications/voicecontroller.desktop"));
    CHECK(install::macos_launch_agent_path("/Users/a") ==
          fs::path("/Users/a/Library/LaunchAgents/com.murderbot1.voicecontroller.plist"));

    CHECK(install::is_dev_build() == (std::string(VC_VERSION_STRING) == "0.0.0"));

    fs::path root = fresh_dir("autostart");
    fs::path home = root / "home";
    fs::create_directories(home);
    EnvGuard env;
    env.set("HOME", home.string());
    env.set("XDG_CONFIG_HOME", "");
    env.set("XDG_DATA_HOME", "");
    env.set("APPIMAGE", "");
    env.set("VC_UPDATE_TARGET", (root / "VoiceController-linux-x86_64.AppImage").string());

#ifdef __APPLE__
    fs::path autostart_path = home / "Library" / "LaunchAgents" / "com.murderbot1.voicecontroller.plist";
    const std::string expected_exec = exe_path().string();
#else
    fs::path autostart_path = home / ".config" / "autostart" / "voicecontroller.desktop";
    const std::string expected_exec = (root / "VoiceController-linux-x86_64.AppImage").string();
#endif
    CHECK(!install::autostart_enabled());
    CHECK(install::set_autostart(true));
    CHECK(install::autostart_enabled());
    CHECK(fs::exists(autostart_path));
    std::string contents = read_file(autostart_path);
    CHECK(contains(contents, expected_exec));
    CHECK(contains(contents, "--autostart"));
    CHECK(install::set_autostart(false));
    CHECK(!install::autostart_enabled());
    CHECK(!fs::exists(autostart_path));
    CHECK(install::set_autostart(false));  // disabling twice is fine

    CHECK(install::create_start_menu_shortcut());
#ifdef __APPLE__
    CHECK(!fs::exists(home / ".local"));
#else
    fs::path launcher = home / ".local" / "share" / "applications" / "voicecontroller.desktop";
    CHECK(fs::exists(launcher));
    std::string launcher_text = read_file(launcher);
    CHECK(contains(launcher_text, "Exec=\"" + expected_exec + "\"\n"));
    CHECK(contains(launcher_text, "Type=Application"));
#endif
    std::error_code ec;
    fs::remove_all(root, ec);
}

// ------------------------------------------------------------------------------------------ staging / rollback

TEST(unix_apply_staged_file_swap_and_failures) {
    fs::path dir = fresh_dir("swap");
    std::string err;
    write_file(dir / "app", "OLD");
    write_file(dir / "app.new", "NEW");
    CHECK(updater::apply_staged(dir / "app", dir / "app.new", &err));
    CHECK(err.empty());
    CHECK(read_file(dir / "app") == "NEW");
    CHECK(read_file(dir / "app.old") == "OLD");
    CHECK(!fs::exists(dir / "app.new"));

    // A second update refreshes .old.
    write_file(dir / "app.new", "NEWER");
    CHECK(updater::apply_staged(dir / "app", dir / "app.new", &err));
    CHECK(read_file(dir / "app") == "NEWER");
    CHECK(read_file(dir / "app.old") == "NEW");

    // Missing staged file: error, current untouched.
    err.clear();
    CHECK(!updater::apply_staged(dir / "app", dir / "missing.new", &err));
    CHECK(!err.empty());
    CHECK(read_file(dir / "app") == "NEWER");
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST(unix_apply_staged_bundle_swap_and_rollback) {
    fs::path dir = fresh_dir("bundle");
    fs::path bundle = dir / "VoiceController.app";
    write_file(bundle / "Contents" / "MacOS" / "voicecontroller", "V1");

    // Missing staged bundle: error, bundle untouched.
    std::string err;
    CHECK(!updater::apply_staged(bundle, dir / "missing.app", &err));
    CHECK(!err.empty());
    CHECK(read_file(bundle / "Contents" / "MacOS" / "voicecontroller") == "V1");

    // Rollback: a staged path that disappears when the current bundle is moved aside makes the install rename fail;
    // the original bundle must be restored from .old.
    fs::path nested = bundle / "Contents" / "new.app";
    write_file(nested / "Contents" / "MacOS" / "voicecontroller", "NESTED");
    err.clear();
    CHECK(!updater::apply_staged(bundle, nested, &err));
    CHECK(!err.empty());
    CHECK(read_file(bundle / "Contents" / "MacOS" / "voicecontroller") == "V1");
    CHECK(!fs::exists(dir / "VoiceController.app.old"));
    std::error_code ec;
    fs::remove_all(nested, ec);

    // Successful bundle swap (a directory staged next to the bundle, like the unzipped .app on macOS).
    fs::path staged = dir / "staged" / "VoiceController.app";
    write_file(staged / "Contents" / "MacOS" / "voicecontroller", "V2");
    err.clear();
    CHECK(updater::apply_staged(bundle, staged, &err));
    CHECK(err.empty());
    CHECK(read_file(bundle / "Contents" / "MacOS" / "voicecontroller") == "V2");
    CHECK(read_file(dir / "VoiceController.app.old" / "Contents" / "MacOS" / "voicecontroller") == "V1");
    CHECK(!fs::exists(staged));

    // Installing over a path that does not exist yet simply moves the new version in.
    fs::path fresh = dir / "Fresh.app";
    CHECK(updater::apply_staged(fresh, bundle, &err));
    CHECK(read_file(fresh / "Contents" / "MacOS" / "voicecontroller") == "V2");
    fs::remove_all(dir, ec);
}

// ------------------------------------------------------------------------------------------ download -> verify -> apply

TEST(unix_download_verify_stage_apply_and_reject_bad_checksums) {
    fs::path root = fresh_dir("download");
    EnvGuard env;
    env.set("VC_UPDATE_TARGET", (root / "VoiceController-linux-x86_64.AppImage").string());
    fs::path target = root / "VoiceController-linux-x86_64.AppImage";
    fs::path staged = fs::path(target.string() + ".new");
    CHECK(install::old_exe_path() == fs::path(target.string() + ".old"));

    const std::string payload = "FAKE-APPIMAGE-PAYLOAD-v2";
    const std::string good = sha256_bytes(payload);
    const std::string asset_name = "VoiceController-linux-x86_64.AppImage";
    const std::string sums = good + "  " + asset_name + "\n" + sha256_bytes("other") + "  VoiceController-linux-aarch64.AppImage\n";

    // 1) Happy path: download, verify against SHA256SUMS, stage, apply, clean up .old.
    write_file(target, "OLD");
    {
        MiniServer srv(2, [&](const std::string& req) {
            if (req.rfind("GET /asset", 0) == 0) return reply(200, payload);
            if (req.rfind("GET /SHA256SUMS", 0) == 0) return reply(200, sums);
            return reply(404, "no");
        });
        updater::UpdateInfo info;
        info.asset_name = asset_name;
        info.asset_url = srv.url("/asset");
        info.exe_url = info.asset_url;
        info.sha_url = srv.url("/SHA256SUMS");
        info.sha256 = good;
        std::string err;
        fs::path out_staged;
        double progress = 0.0;
        CHECK(updater::download_verified(info, [&](double p) { progress = p; }, nullptr, &out_staged, &err));
        CHECK(err.empty());
        CHECK(out_staged == staged);
        CHECK(read_file(staged) == payload);
        CHECK(progress > 0.0);
        CHECK(updater::apply_staged(staged, &err));
        CHECK(err.empty());
        CHECK(read_file(target) == payload);
        CHECK(read_file(fs::path(target.string() + ".old")) == "OLD");
        CHECK(!fs::exists(staged));
        install::cleanup_old_exe();
        CHECK(!fs::exists(fs::path(target.string() + ".old")));
    }

    // 2) Tampered payload: checksum mismatch, staged file discarded, installed file untouched.
    write_file(target, "OLD2");
    {
        MiniServer srv(2, [&](const std::string& req) {
            if (req.rfind("GET /asset", 0) == 0) return reply(200, "TAMPERED");
            return reply(200, sums);
        });
        updater::UpdateInfo info;
        info.asset_name = asset_name;
        info.asset_url = srv.url("/asset");
        info.sha_url = srv.url("/SHA256SUMS");
        info.sha256 = good;
        std::string err;
        fs::path out_staged;
        CHECK(!updater::download_verified(info, nullptr, nullptr, &out_staged, &err));
        CHECK(contains(err, "mismatch"));
        CHECK(!fs::exists(staged));
        CHECK(read_file(target) == "OLD2");
    }

    // 3) GitHub digest disagrees with the fetched SHA256SUMS entry: rejected.
    {
        MiniServer srv(2, [&](const std::string& req) {
            if (req.rfind("GET /asset", 0) == 0) return reply(200, payload);
            return reply(200, sums);
        });
        updater::UpdateInfo info;
        info.asset_name = asset_name;
        info.asset_url = srv.url("/asset");
        info.sha_url = srv.url("/SHA256SUMS");
        info.digest = std::string(64, '0');
        std::string err;
        fs::path out_staged;
        CHECK(!updater::download_verified(info, nullptr, nullptr, &out_staged, &err));
        CHECK(contains(err, "disagree"));
        CHECK(!fs::exists(staged));
    }

    // 4) Digest only (no checksum file): accepted when it matches the payload.
    {
        MiniServer srv(1, [&](const std::string&) { return reply(200, payload); });
        updater::UpdateInfo info;
        info.asset_name = asset_name;
        info.asset_url = srv.url("/asset");
        info.digest = good;
        info.sha256 = good;
        std::string err;
        fs::path out_staged;
        CHECK(updater::download_verified(info, nullptr, nullptr, &out_staged, &err));
        CHECK(out_staged == staged);
    }

    // 5) No checksum anywhere: rejected and discarded.
    {
        MiniServer srv(1, [&](const std::string&) { return reply(200, payload); });
        updater::UpdateInfo info;
        info.asset_name = asset_name;
        info.asset_url = srv.url("/asset");
        std::string err;
        fs::path out_staged;
        CHECK(!updater::download_verified(info, nullptr, nullptr, &out_staged, &err));
        CHECK(contains(err, "no checksum"));
        CHECK(!fs::exists(staged));
    }

    std::error_code ec;
    fs::remove_all(root, ec);
}

// ------------------------------------------------------------------------------------------ single instance

TEST(unix_single_instance_lock_and_notify) {
    fs::path root = fresh_dir("single");
    EnvGuard env;
    env.set("VC_RUNTIME_DIR", (root / "run").string());
    const std::string uid = std::to_string((long)getuid());
    CHECK(install::single_instance_lock_path() == root / "run" / ("voicecontroller-" + uid + ".lock"));
    CHECK(install::single_instance_socket_path() == root / "run" / ("voicecontroller-" + uid + ".sock"));
    CHECK(!install::another_instance_running());

    // Stale socket file from a crashed process is replaced by the primary.
    fs::create_directories(root / "run");
    write_file(install::single_instance_socket_path(), "stale");

    std::atomic<int> activations{0};
    {
        install::SingleInstance primary;
        CHECK(!primary.is_primary());
        CHECK(primary.acquire([&] { activations++; }));
        CHECK(primary.is_primary());
        // We own the lock ourselves, so we are not "another" instance.
        CHECK(!install::another_instance_running());
        CHECK(fs::exists(install::single_instance_lock_path()));

        {
            install::SingleInstance second;
            CHECK(!second.acquire([] {}));  // already locked
            CHECK(!second.is_primary());
            CHECK(second.notify_primary());
        }
        CHECK(wait_for([&] { return activations.load() == 1; }, 5000));
        CHECK(primary.notify_primary());
        CHECK(wait_for([&] { return activations.load() == 2; }, 5000));
        {
            install::SingleInstance third;
            CHECK(!third.acquire([] {}));  // still locked by primary
        }
    }
    // Primary destroyed: the lock is free and notify reports failure instead of hanging.
    {
        install::SingleInstance no_primary;
        CHECK(!no_primary.notify_primary());
        CHECK(!install::another_instance_running());
        CHECK(no_primary.acquire([] {}));
        CHECK(no_primary.is_primary());
    }
    std::error_code ec;
    fs::remove_all(root, ec);
}

TEST(unix_single_instance_cross_process) {
    fs::path root = fresh_dir("single_proc");
    EnvGuard env;
    env.set("VC_RUNTIME_DIR", (root / "run").string());
    CHECK(!install::another_instance_running());

    int ready[2], notify[2], done[2];
    CHECK(pipe(ready) == 0 && pipe(notify) == 0 && pipe(done) == 0);
    pid_t pid = fork();
    if (pid == 0) {
        close(ready[0]);
        close(notify[0]);
        close(done[1]);
        install::SingleInstance child;
        bool ok = child.acquire([&] {
            char c = 'Y';
            (void)!write(notify[1], &c, 1);
        });
        char status = ok ? '1' : '0';
        (void)!write(ready[1], &status, 1);
        if (!ok) _exit(2);
        char go = 0;
        (void)!read(done[0], &go, 1);  // hold the lock until the parent tells us to exit
        _exit(0);
    }
    CHECK(pid > 0);
    close(ready[1]);
    close(notify[1]);
    close(done[0]);

    char status = 0;
    CHECK(read(ready[0], &status, 1) == 1);
    CHECK(status == '1');
    CHECK(install::another_instance_running());

    install::SingleInstance second;
    CHECK(!second.acquire([] {}));  // the child owns the lock
    CHECK(second.notify_primary());
    pollfd np{notify[0], POLLIN, 0};
    CHECK(poll(&np, 1, 5000) > 0);
    char got = 0;
    CHECK(read(notify[0], &got, 1) == 1 && got == 'Y');

    // While the child holds the lock, another acquire with a short retry also fails.
    install::SingleInstance retrying;
    auto t0 = std::chrono::steady_clock::now();
    CHECK(!retrying.acquire([] {}, 150));
    CHECK(std::chrono::steady_clock::now() - t0 >= std::chrono::milliseconds(100));

    char go = 1;
    (void)!write(done[1], &go, 1);
    int wstatus = 0;
    waitpid(pid, &wstatus, 0);
    close(ready[0]);
    close(notify[0]);
    close(done[1]);

    // Lock released by the exiting child: not running, and this process can now become the primary.
    CHECK(!install::another_instance_running());
    CHECK(second.acquire([] {}));
    CHECK(second.is_primary());
    CHECK(second.notify_primary());
    std::error_code ec;
    fs::remove_all(root, ec);
}

// ------------------------------------------------------------------------------------------ version probe

TEST(unix_query_exe_version) {
    fs::path dir = fresh_dir("version");
    fs::path script = dir / "VoiceController";
    write_file(script, "#!/bin/sh\necho \"VoiceController 9.9.9\"\n");
    ::chmod(script.c_str(), 0755);
    CHECK(install::query_exe_version(script) == "9.9.9");
    CHECK(install::query_exe_version(dir / "missing").empty());
    std::error_code ec;
    fs::remove_all(dir, ec);
}

#endif  // !_WIN32
