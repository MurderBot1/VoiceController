#include "update/updater.h"

#include <windows.h>

#include <nlohmann/json.hpp>

#include "net/hash.h"
#include "net/http.h"
#include "platform/update_assets.h"
#include "util.h"

namespace vc::updater {
using nlohmann::json;
namespace fs = std::filesystem;

// Windows: the updater parses the release for the host OS/arch (VoiceController.exe) and swaps the installed exe.
// macOS/Linux live in src/posix/self_update_unix.cpp; both share asset selection in platform/update_assets.cpp.

UpdateInfo parse_release(const std::string& body, const std::string& current) {
    UpdateInfo u;
    json j = json::parse(body, nullptr, false);
    if (!j.is_object() || j.value("draft", false)) return u;
    u.tag = j.value("tag_name", "");
    if (u.tag.empty()) return u;
    u.version = u.tag[0] == 'v' ? u.tag.substr(1) : u.tag;
    u.notes = j.value("body", "");
    AssetPick pick = pick_asset(body, TargetOs::Windows, host_arch());
    if (pick.found) {
        u.asset_name = pick.name;
        u.asset_url = pick.url;
        u.exe_url = pick.url;
        u.sha_url = pick.sha_url;
        u.digest = pick.digest;
        u.sha256 = pick.sha256;
    }
    u.available = !u.exe_url.empty() && compare_versions(u.version, current) > 0;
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
        const std::string want = asset_name_for(TargetOs::Windows, host_arch());
        body.clear();
        for (auto& rel : arr) {
            if (rel.value("draft", false)) continue;
            bool has_asset = false;
            if (rel.contains("assets"))
                for (auto& a : rel["assets"]) if (a.is_object() && a.value("name", "") == want) has_asset = true;
            if (has_asset) { body = rel.dump(); break; }
        }
        if (body.empty()) { if (err) *err = "no application release found"; return false; }
    }
    *out = parse_release(body, current);
    return true;
}

bool download_verified(const UpdateInfo& info, const std::function<void(double)>& progress, const std::atomic<bool>* cancel,
                       fs::path* staged, std::string* err) {
    fs::path dst = install_exe_path();
    dst += L".new";
    std::error_code ec;
    fs::remove(dst, ec);
    DownloadOptions opt;
    opt.cancel = cancel;
    opt.progress = [&](uint64_t d, uint64_t t) { if (progress && t) progress((double)d / (double)t); };
    if (!http_download(info.exe_url, dst, opt, err)) return false;

    // Trust anchor: the checksum file published next to the exe (and GitHub's own asset digest when present).
    std::string expected;
    if (!info.sha_url.empty()) {
        HttpRequest r;
        r.url = info.sha_url;
        r.timeout_ms = 20000;
        auto resp = http_request(r);
        if (resp.ok()) expected = parse_sha256_file(resp.body);
    }
    if (expected.empty()) expected = info.digest;
    if (expected.empty()) { fs::remove(dst, ec); if (err) *err = "no checksum published for this release"; return false; }
    if (!info.digest.empty() && info.digest != expected) { fs::remove(dst, ec); if (err) *err = "checksum sources disagree"; return false; }
    std::string actual = sha256_file(dst);
    if (actual != expected) {
        fs::remove(dst, ec);
        if (err) *err = "checksum mismatch - download discarded";
        return false;
    }
    *staged = dst;
    return true;
}

bool apply_staged(const fs::path& staged, std::string* err) { return apply_staged(install_exe_path(), staged, err); }

bool apply_staged(const fs::path& cur, const fs::path& staged, std::string* err) {
    fs::path old = cur;
    old += L".old";
    std::error_code ec;
    fs::remove(old, ec);
    // A running exe cannot be overwritten, but it can be renamed.
    if (!MoveFileExW(cur.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        if (err) *err = "could not move the current program aside, error " + std::to_string(GetLastError());
        return false;
    }
    if (!MoveFileExW(staged.c_str(), cur.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DWORD e = GetLastError();
        MoveFileExW(old.c_str(), cur.c_str(), MOVEFILE_REPLACE_EXISTING);  // roll back
        if (err) *err = "could not install the new version (rolled back), error " + std::to_string(e);
        return false;
    }
    return true;
}

bool restart_after_update(std::string* err) {
    std::wstring cmd = L"\"" + install_exe_path().wstring() + L"\" --post-update";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        if (err) *err = "could not restart the updated program, error " + std::to_string(GetLastError());
        return false;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
}

}  // namespace vc::updater
