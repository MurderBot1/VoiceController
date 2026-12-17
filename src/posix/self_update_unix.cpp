// macOS/Linux auto-update (Windows uses src/update/updater.cpp). Implements the updater.h API on top of the
// shared release-asset selection in platform/update_assets.cpp:
//   Linux: downloads the AppImage to <AppImage>.new, verifies SHA-256, atomically renames the running AppImage to
//          .old and the new file into place, then re-execs it.
//   macOS: downloads VoiceController-macos-<arch>.zip to <VoiceController.app>.new, verifies SHA-256, unzips the
//          new .app to a temp dir next to the bundle, verifies its code signature when it has one, swaps the bundle
//          (old -> .old, new -> current; rollback on failure) and relaunches with `open -n`.
// Callers must only apply a staged update when the app is idle (same contract as Windows).
#include "update/updater.h"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

#include <unistd.h>

#include "net/hash.h"
#include "net/http.h"
#include "platform/process.h"
#include "platform/update_assets.h"
#include "util.h"

namespace vc::updater {
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

bool ends_with(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool is_app_bundle_path(const fs::path& p) { return ends_with(p.filename().string(), ".app"); }

// Renames `cur` to `cur.old` and `replacement` to `cur`, restoring `cur` from `.old` when the second rename
// fails. Works for regular files (AppImages/executables) and directories (.app bundles).
bool swap_path(const fs::path& cur, const fs::path& replacement, std::string* err) {
    if (cur.empty() || replacement.empty()) {
        if (err) *err = "invalid update path";
        return false;
    }
    std::error_code ec;
    if (!fs::exists(replacement, ec)) {
        if (err) *err = "staged update is missing";
        return false;
    }
    fs::path old = cur;
    old += ".old";
    fs::remove_all(old, ec);
    bool had_current = fs::exists(cur, ec);
    if (had_current) {
        fs::rename(cur, old, ec);
        if (ec) {
            if (err) *err = "could not move the current version aside: " + ec.message();
            return false;
        }
    }
    fs::rename(replacement, cur, ec);
    if (ec) {
        std::string why = ec.message();
        if (had_current) {
            std::error_code rollback_ec;
            fs::rename(old, cur, rollback_ec);
        }
        if (err) *err = "could not install the new version (rolled back): " + why;
        return false;
    }
    return true;
}

#ifdef __APPLE__
// Verifies the bundle's code signature when it carries one (ad-hoc or Developer ID; `codesign` verifies both).
// Bundles without Contents/_CodeSignature (local/test builds) and hosts without `codesign` pass unchanged.
bool verify_bundle_signature(const fs::path& app, std::string* err) {
    std::error_code ec;
    if (!fs::exists(app / "Contents" / "_CodeSignature", ec)) return true;
    platform::ProcessOptions o;
    o.timeout_ms = 30000;
    o.max_output = 4096;
    auto r = platform::run_process({"codesign", "--verify", "--deep", "--strict", app.string()}, o);
    if (!r.started) return true;
    if (r.exit_code != 0) {
        if (err) *err = "the downloaded app failed code signature verification";
        return false;
    }
    return true;
}

// Extracts the .app from the downloaded zip into `dir` and returns the bundle path (empty on failure).
fs::path extract_app_bundle(const fs::path& zip, const fs::path& dir, std::string* err) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    platform::ProcessOptions o;
    o.timeout_ms = 180000;
    o.max_output = 8192;
    auto r = platform::run_process({"ditto", "-x", "-k", zip.string(), dir.string()}, o);
    if (!r.started || r.exit_code != 0) {
        auto r2 = platform::run_process({"unzip", "-q", "-o", zip.string(), "-d", dir.string()}, o);
        if (!r2.started || r2.exit_code != 0) {
            if (err) *err = "could not unzip the downloaded app update";
            return {};
        }
    }
    fs::path app;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const auto& e = *it;
        std::error_code is_dir_ec;
        if (e.is_directory(is_dir_ec) && is_app_bundle_path(e.path())) {
            app = e.path();
            break;
        }
    }
    if (app.empty() && err) *err = "the update archive does not contain a .app bundle";
    return app;
}
#endif

}  // namespace

fs::path update_target_path() {
    const char* override_target = std::getenv("VC_UPDATE_TARGET");  // tests / sandboxes
    if (override_target && *override_target) return fs::path(override_target);
    const char* appimage = std::getenv("APPIMAGE");  // set by the AppImage runtime to the .AppImage file path
    return update_target_for(host_os(), exe_path(), appimage ? appimage : "");
}

UpdateInfo parse_release(const std::string& body, const std::string& current) {
    UpdateInfo u;
    json j = json::parse(body, nullptr, false);
    if (!j.is_object() || j.value("draft", false)) return u;
    u.tag = j.value("tag_name", "");
    if (u.tag.empty()) return u;
    u.version = u.tag[0] == 'v' ? u.tag.substr(1) : u.tag;
    u.notes = j.value("body", "");
    AssetPick pick = pick_asset(body, host_os(), host_arch());
    if (pick.found) {
        u.asset_name = pick.name;
        u.asset_url = pick.url;
        u.exe_url = pick.url;
        u.sha_url = pick.sha_url;
        u.digest = pick.digest;
        u.sha256 = pick.sha256;
    }
    u.available = !u.asset_url.empty() && compare_versions(u.version, current) > 0;
    return u;
}

bool check_latest(const std::string& current, bool beta, UpdateInfo* out, std::string* err) {
    HttpRequest req;
    req.url = std::string("https://api.github.com/repos/") + kRepo + (beta ? "/releases?per_page=15" : "/releases/latest");
    req.headers = {{"Accept", "application/vnd.github+json"}, {"X-GitHub-Api-Version", "2022-11-28"}};
    req.timeout_ms = 20000;
    auto resp = http_request(req);
    if (!resp.error.empty()) { if (err) *err = resp.error; return false; }
    if (resp.status == 403 || resp.status == 429) { if (err) *err = "GitHub rate limit reached"; return false; }
    if (!resp.ok()) { if (err) *err = "HTTP " + std::to_string(resp.status); return false; }
    std::string body = resp.body;
    if (beta) {
        json arr = json::parse(body, nullptr, false);
        if (!arr.is_array() || arr.empty()) { if (err) *err = "no releases found"; return false; }
        const std::string want = asset_name_for(host_os(), host_arch());
        body.clear();
        for (auto& rel : arr) {
            if (!rel.is_object() || rel.value("draft", false)) continue;
            bool has_asset = false;
            if (rel.contains("assets") && rel["assets"].is_array())
                for (auto& a : rel["assets"])
                    if (a.is_object() && a.value("name", "") == want) has_asset = true;
            if (has_asset) { body = rel.dump(); break; }
        }
        if (body.empty()) { if (err) *err = "no application release found"; return false; }
    }
    *out = parse_release(body, current);
    return true;
}

bool download_verified(const UpdateInfo& info, const std::function<void(double)>& progress, const std::atomic<bool>* cancel,
                       fs::path* staged, std::string* err) {
    const fs::path target = update_target_path();
    if (target.empty()) {
        if (err) *err = "cannot determine where this copy of VoiceController is installed";
        return false;
    }
    fs::path dst = target;
    dst += ".new";
    std::error_code ec;
    fs::remove_all(dst, ec);

    const std::string asset_name = info.asset_name.empty() ? asset_name_for(host_os(), host_arch()) : info.asset_name;
    const std::string url = info.asset_url.empty() ? info.exe_url : info.asset_url;
    if (url.empty() || asset_name.empty()) {
        if (err) *err = "no update asset is available for this system";
        return false;
    }

    DownloadOptions opt;
    opt.cancel = cancel;
    opt.progress = [&](uint64_t d, uint64_t t) { if (progress && t) progress((double)d / (double)t); };
    if (!http_download(url, dst, opt, err)) return false;

    // Trust anchor: SHA256SUMS published with the release (and GitHub's own asset digest when present).
    std::string expected;
    if (!info.sha_url.empty()) {
        HttpRequest r;
        r.url = info.sha_url;
        r.timeout_ms = 20000;
        auto resp = http_request(r);
        if (resp.ok()) expected = parse_sha256_sums(resp.body, asset_name);
    }
    if (expected.empty()) expected = info.sha256.empty() ? info.digest : info.sha256;
    if (expected.empty()) {
        fs::remove_all(dst, ec);
        if (err) *err = "no checksum published for this release";
        return false;
    }
    if (!info.digest.empty() && info.digest != expected) {
        fs::remove_all(dst, ec);
        if (err) *err = "checksum sources disagree";
        return false;
    }
    if (!info.sha256.empty() && info.sha256 != expected) {
        fs::remove_all(dst, ec);
        if (err) *err = "checksum sources disagree";
        return false;
    }
    std::string actual = sha256_file(dst);
    if (actual.empty() || actual != expected) {
        fs::remove_all(dst, ec);
        if (err) *err = "checksum mismatch - download discarded";
        return false;
    }
    if (staged) *staged = dst;
    return true;
}

bool apply_staged(const fs::path& staged, std::string* err) { return apply_staged(update_target_path(), staged, err); }

bool apply_staged(const fs::path& cur, const fs::path& staged, std::string* err) {
    if (cur.empty()) {
        if (err) *err = "cannot determine where this copy of VoiceController is installed";
        return false;
    }
    std::error_code ec;
    if (staged.empty() || !fs::exists(staged, ec)) {
        if (err) *err = "staged update is missing";
        return false;
    }

    const bool bundle = is_app_bundle_path(cur);
    fs::path replacement = staged;
    fs::path temp_dir;
    bool staged_is_archive = false;

    if (bundle && !fs::is_directory(staged, ec)) {
#ifdef __APPLE__
        // Unzip next to the current bundle (same filesystem, so the swap is a rename) into a private temp dir.
        temp_dir = cur.parent_path() / (".vc-update-" + std::to_string((long)::getpid()));
        fs::remove_all(temp_dir, ec);
        fs::path app = extract_app_bundle(staged, temp_dir, err);
        if (app.empty()) {
            fs::remove_all(temp_dir, ec);
            return false;
        }
        if (!verify_bundle_signature(app, err)) {
            fs::remove_all(temp_dir, ec);
            return false;
        }
        replacement = app;
        staged_is_archive = true;
#else
        if (err) *err = "app bundle updates are only supported on macOS";
        return false;
#endif
    } else if (bundle) {
#ifdef __APPLE__
        if (!verify_bundle_signature(staged, err)) return false;
#endif
    }

    bool ok = swap_path(cur, replacement, err);
    if (staged_is_archive) {
        if (ok) fs::remove(staged, ec);
        fs::remove_all(temp_dir, ec);
    }
    return ok;
}

bool restart_after_update(std::string* err) {
    const fs::path target = update_target_path();
    if (target.empty()) {
        if (err) *err = "cannot determine where this copy of VoiceController is installed";
        return false;
    }
#ifdef __APPLE__
    if (is_app_bundle_path(target)) {
        platform::ProcessOptions o;
        o.timeout_ms = 15000;
        o.max_output = 4096;
        auto r = platform::run_process({"open", "-n", target.string(), "--args", "--post-update"}, o);
        if (r.started && r.exit_code == 0) return true;
        if (err) *err = "could not relaunch the updated app" + (r.output.empty() ? std::string() : ": " + trim(r.output));
        return false;
    }
#endif
    // Plain executable (Linux AppImage / CLI): re-exec in a detached child so the caller can exit cleanly.
    if (!fs::exists(target)) {
        if (err) *err = "the updated program could not be found";
        return false;
    }
    const std::string path = target.string();
    const pid_t pid = ::fork();
    if (pid < 0) {
        if (err) *err = "could not restart after the update";
        return false;
    }
    if (pid == 0) {
        ::setsid();
        char* const argv[] = {const_cast<char*>(path.c_str()), const_cast<char*>("--post-update"), nullptr};
        ::execv(path.c_str(), argv);
        ::_exit(127);
    }
    return true;
}

}  // namespace vc::updater
