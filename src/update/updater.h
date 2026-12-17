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
    std::string exe_url;
    std::string sha_url;
    std::string digest;    // GitHub-provided sha256 of the exe asset, if any
    std::string notes;
};

constexpr const char* kRepo = "MurderBot1/VoiceController";

// Parses a GitHub "release" JSON object into UpdateInfo (available = newer than `current` and has the exe asset).
UpdateInfo parse_release(const std::string& release_json, const std::string& current_version);

// Queries GitHub Releases (latest stable, or newest prerelease when beta=true).
bool check_latest(const std::string& current_version, bool beta, UpdateInfo* out, std::string* err);

// Downloads the exe to <install>.new and verifies its SHA-256 against the published checksum. Never keeps unverified files.
bool download_verified(const UpdateInfo& info, const std::function<void(double)>& progress, const std::atomic<bool>* cancel,
                       std::filesystem::path* staged, std::string* err);

// Swaps the running installed exe for `staged` (rename current -> .old, staged -> current) and rolls back on failure.
bool apply_staged(const std::filesystem::path& staged, std::string* err);
bool apply_staged(const std::filesystem::path& current, const std::filesystem::path& staged, std::string* err);

// Extracts the hash from a "<hex>  filename" checksum file.
std::string parse_sha256_file(const std::string& text);

}  // namespace vc::updater
