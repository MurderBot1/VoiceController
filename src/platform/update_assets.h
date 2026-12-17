#pragma once
// Pure release-asset selection for the auto-updater on every OS. Shared by the Windows updater
// (src/update/updater.cpp) and the macOS/Linux self-updater (src/posix/self_update_unix.cpp), and compiled into
// vc_portable_core so headless tests can exercise every OS/arch rule on any host.
#include <filesystem>
#include <string>

namespace vc::updater {

enum class TargetOs { Windows, MacOS, Linux };

struct AssetPick {
    bool found = false;
    std::string name;     // selected asset file name, e.g. "VoiceController-macos-arm64.zip"
    std::string url;      // browser_download_url of the selected asset
    std::string digest;   // lower-case sha256 from GitHub's per-asset "digest" field, or ""
    std::string sha_url;  // checksum file asset URL (VoiceController.exe.sha256 or SHA256SUMS), or ""
    std::string sha256;   // lower-case sha256 resolved from the digest or the checksum file, or ""
};

// Canonical release arch for a target: macOS "arm64" | "x86_64"; Linux "x86_64" | "aarch64" (Windows "x86_64" |
// "arm64"). Accepts common aliases (amd64/x64, aarch64/arm64). Returns "" for an unsupported/unknown arch.
std::string canonical_arch(TargetOs os, const std::string& arch);

// Release asset name to download for `os`/`arch`: Windows "VoiceController.exe" (any arch), macOS
// "VoiceController-macos-<arch>.zip", Linux "VoiceController-linux-<arch>.AppImage"; "" when the arch is unsupported.
std::string asset_name_for(TargetOs os, const std::string& arch);

// Name of the checksum file asset that accompanies the selected asset: "VoiceController.exe.sha256" on Windows,
// "SHA256SUMS" on macOS/Linux.
std::string checksum_asset_name(TargetOs os);

// Picks the release asset for `os`/`arch` from a GitHub release JSON object. `checksum_file_text` is the optional
// contents of the release's checksum file (VoiceController.exe.sha256 or SHA256SUMS) used to look up the asset's
// sha256 when no GitHub digest is published. Pure: no network or filesystem access. If the checksum file and the
// GitHub digest disagree the selection is rejected (found = false).
AssetPick pick_asset(const std::string& release_json, TargetOs os, const std::string& arch,
                     const std::string& checksum_file_text = "");

// Extracts the sha256 for `asset_name` from a checksum file: GNU sha256sum lines ("<64 hex>  <name>", optional
// leading '*' on the name) and BSD-style "SHA256 (<name>) = <hex>" lines.
std::string parse_sha256_sums(const std::string& text, const std::string& asset_name);

// Host OS / canonical release arch derived from compile-time platform macros.
TargetOs host_os();
std::string host_arch();

// Path the self-updater replaces (pure, for tests on any host):
//   macOS:   the enclosing *.app bundle when `exe` lives inside one (…/VoiceController.app/Contents/MacOS/bin),
//            otherwise `exe`;
//   Linux:   `appimage_env` ($APPIMAGE) when non-empty (the running AppImage), otherwise `exe`;
//   Windows: `exe` (Windows callers use install_exe_path()).
std::filesystem::path update_target_for(TargetOs os, const std::filesystem::path& exe, const std::string& appimage_env);

}  // namespace vc::updater
