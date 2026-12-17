#include "platform/update_assets.h"

#include <nlohmann/json.hpp>

#include <cctype>

#include "update/updater.h"  // parse_sha256_file is part of the updater API but needs no OS code
#include "util.h"

namespace vc::updater {
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

bool is_sha256_hex(const std::string& s) {
    if (s.size() != 64) return false;
    for (unsigned char c : s)
        if (!isxdigit(c)) return false;
    return true;
}

bool ends_with(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string unquote_name(std::string name) {
    name = trim(name);
    if (!name.empty() && name[0] == '*') name.erase(0, 1);  // binary marker used by sha256sum -b
    if (!name.empty() && name[0] == '"' && name.back() == '"' && name.size() >= 2) name = name.substr(1, name.size() - 2);
    return name;
}

}  // namespace

std::string canonical_arch(TargetOs os, const std::string& arch) {
    std::string a = to_lower(trim(arch));
    if (a == "amd64" || a == "x64") a = "x86_64";
    if (a == "arm64" || a == "aarch64") a = "arm";
    if (os == TargetOs::MacOS) {
        if (a == "x86_64") return "x86_64";
        if (a == "arm") return "arm64";
        return {};
    }
    if (a == "x86_64") return "x86_64";
    if (a == "arm") return os == TargetOs::Windows ? "arm64" : "aarch64";
    return {};
}

std::string asset_name_for(TargetOs os, const std::string& arch) {
    if (os == TargetOs::Windows) return "VoiceController.exe";
    std::string a = canonical_arch(os, arch);
    if (a.empty()) return {};
    if (os == TargetOs::MacOS) return "VoiceController-macos-" + a + ".zip";
    return "VoiceController-linux-" + a + ".AppImage";
}

std::string checksum_asset_name(TargetOs os) {
    return os == TargetOs::Windows ? "VoiceController.exe.sha256" : "SHA256SUMS";
}

std::string parse_sha256_file(const std::string& text) {
    std::string t = trim(text);
    size_t i = 0;
    while (i < t.size() && isxdigit((unsigned char)t[i])) ++i;
    return i == 64 ? to_lower(t.substr(0, 64)) : std::string();
}

std::string parse_sha256_sums(const std::string& text, const std::string& asset_name) {
    if (asset_name.empty()) return {};
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (nl == std::string::npos) pos = text.size() + 1;
        else pos = nl + 1;
        line = trim(line);
        if (line.empty()) continue;
        // BSD style: SHA256 (name) = hex
        if (line.rfind("SHA256", 0) == 0) {
            size_t lp = line.find('(');
            size_t rp = line.rfind(')');
            size_t eq = line.rfind('=');
            if (lp != std::string::npos && rp != std::string::npos && eq != std::string::npos && lp < rp && rp < eq &&
                line.substr(lp + 1, rp - lp - 1) == asset_name) {
                std::string h = to_lower(trim(line.substr(eq + 1)));
                if (is_sha256_hex(h)) return h;
            }
            continue;
        }
        // GNU style: <hex>  <name>  (also "<hex> *<name>" and "<hex> <name>")
        if (line.size() < 64 || !is_sha256_hex(line.substr(0, 64))) continue;
        size_t i = 64;
        if (i >= line.size() || !isspace((unsigned char)line[i])) continue;
        while (i < line.size() && isspace((unsigned char)line[i])) ++i;
        if (unquote_name(line.substr(i)) == asset_name) return to_lower(line.substr(0, 64));
    }
    return {};
}

AssetPick pick_asset(const std::string& release_json, TargetOs os, const std::string& arch,
                     const std::string& checksum_file_text) {
    json j = json::parse(release_json, nullptr, false);
    if (!j.is_object() || j.value("draft", false)) return {};
    const std::string want = asset_name_for(os, arch);
    if (want.empty() || !j.contains("assets") || !j["assets"].is_array()) return {};

    AssetPick out;
    const std::string sum_name = checksum_asset_name(os);
    for (const auto& a : j["assets"]) {
        if (!a.is_object()) continue;
        std::string name = a.value("name", "");
        std::string url = a.value("browser_download_url", "");
        if (name == want) {
            out.found = true;
            out.name = name;
            out.url = url;
            // Same permissive parsing as the original Windows updater: GitHub digests are "sha256:<hex>".
            std::string d = to_lower(a.value("digest", ""));
            if (d.rfind("sha256:", 0) == 0) d.erase(0, 7);
            if (!d.empty()) out.digest = d;
        } else if (name == sum_name) {
            out.sha_url = url;
        }
    }
    if (!out.found || out.url.empty()) return {};

    std::string from_sums = parse_sha256_sums(checksum_file_text, want);
    if (!from_sums.empty() && !out.digest.empty() && from_sums != out.digest) return {};  // sources disagree
    out.sha256 = !out.digest.empty() ? out.digest : from_sums;
    return out;
}

TargetOs host_os() {
#if defined(_WIN32)
    return TargetOs::Windows;
#elif defined(__APPLE__)
    return TargetOs::MacOS;
#else
    return TargetOs::Linux;
#endif
}

std::string host_arch() {
#if defined(_M_X64) || defined(__x86_64__)
    return "x86_64";
#elif defined(_M_ARM64) || defined(__aarch64__)
    return host_os() == TargetOs::Linux ? "aarch64" : "arm64";
#else
    return {};
#endif
}

fs::path update_target_for(TargetOs os, const fs::path& exe, const std::string& appimage_env) {
    if (os == TargetOs::MacOS) {
        fs::path bundle;
        for (const auto& part : exe) {
            bundle /= part;
            if (ends_with(part.string(), ".app")) return bundle;
        }
        return exe;
    }
    if (os == TargetOs::Linux && !appimage_env.empty()) return fs::path(appimage_env);
    return exe;
}

}  // namespace vc::updater
