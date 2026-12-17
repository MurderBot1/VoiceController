#pragma once
#include <atomic>
#include <filesystem>
#include <functional>
#include <string>

namespace vc::updater {

struct UpdateInfo {
    bool available = false;
    std::string tag;       // e.g. v0.1.12
    std::string version;   // 0.1.12
    std::string exe_url;   // legacy name for the selected asset URL (Windows exe); kept filled on every OS
    std::string sha_url;   // URL of the published checksum file
    std::string digest;    // GitHub-provided sha256 of the selected asset, if any
    std::string notes;
    // OS/arch-aware asset selection (see platform/update_assets.h):
    std::string asset_name;  // e.g. VoiceController.exe, VoiceController-macos-arm64.zip, VoiceController-linux-x86_64.AppImage
    std::string asset_url;   // download URL of asset_name
    std::string sha256;      // expected lower-case sha256 (GitHub digest or published checksum file), if known
};

constexpr const char* kRepo = "MurderBot1/VoiceController";

// Parses a GitHub "release" JSON object into UpdateInfo (available = newer than `current` and has the asset for
// this OS/arch). Asset selection is shared across platforms via platform/update_assets.h.
UpdateInfo parse_release(const std::string& release_json, const std::string& current_version);

// Queries GitHub Releases (latest stable, or newest prerelease when beta=true).
bool check_latest(const std::string& current_version, bool beta, UpdateInfo* out, std::string* err);

// Downloads the selected asset to <target>.new and verifies its SHA-256 against the published checksum.
// Never keeps unverified files.
bool download_verified(const UpdateInfo& info, const std::function<void(double)>& progress, const std::atomic<bool>* cancel,
                       std::filesystem::path* staged, std::string* err);

// Applies a downloaded update (Windows: exe swap; macOS: bundle replace; Linux: AppImage replace) and rolls back
// on failure. Callers must only call this when the app is idle. The previous version is kept as `<target>.old`.
bool apply_staged(const std::filesystem::path& staged, std::string* err);
bool apply_staged(const std::filesystem::path& current, const std::filesystem::path& staged, std::string* err);

// Starts the freshly installed version again (`--post-update`).
bool restart_after_update(std::string* err);

// Extracts the hash from a "<hex>  filename" checksum file (or a SHA256SUMS entry for the target asset).
std::string parse_sha256_file(const std::string& text);

#ifndef _WIN32
// macOS/Linux (src/posix/self_update_unix.cpp): the file or .app bundle this copy of VoiceController was started
// from and that self-update replaces. $VC_UPDATE_TARGET overrides it (tests/sandboxes); Linux prefers $APPIMAGE.
std::filesystem::path update_target_path();
#endif

}  // namespace vc::updater
