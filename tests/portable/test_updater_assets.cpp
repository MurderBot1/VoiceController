// Headless tests for OS/arch-aware release asset selection (platform/update_assets.*): recorded GitHub release
// JSON covering all three OSes and arches, SHA256SUMS / .sha256 parsing, checksum cross-checking and update target paths.
// Compiled on every OS (vc_portable_tests) and uses only pure functions from vc_portable_core.
#include <filesystem>
#include <string>

#include "platform/update_assets.h"
#include "test.h"
#include "update/updater.h"

using namespace vc::updater;
namespace fs = std::filesystem;

namespace {

std::string hx(char c) { return std::string(64, c); }

// Recorded release in the shape returned by GitHub's /releases/latest (Windows job + unix packaging job assets).
std::string release_json(bool with_digests) {
    auto digest = [&](char c) { return with_digests ? std::string(",\"digest\":\"sha256:") + hx(c) + "\"" : std::string(); };
    std::string a = "https://github.com/MurderBot1/VoiceController/releases/download/v0.1.12/";
    return R"({"tag_name":"v0.1.12","draft":false,"prerelease":false,"body":"Fixes and improvements","assets":[)"
           R"({"name":"VoiceController.exe","browser_download_url":")" + a + R"(VoiceController.exe")" + digest('a') + "},"
           R"({"name":"VoiceController.exe.sha256","browser_download_url":")" + a + R"(VoiceController.exe.sha256"},)"
           R"({"name":"VoiceController-macos-arm64.zip","browser_download_url":")" + a + R"(VoiceController-macos-arm64.zip")" + digest('b') + "},"
           R"({"name":"VoiceController-macos-x86_64.zip","browser_download_url":")" + a + R"(VoiceController-macos-x86_64.zip")" + digest('c') + "},"
           R"({"name":"VoiceController-macos-arm64.dmg","browser_download_url":")" + a + R"(VoiceController-macos-arm64.dmg")" + digest('d') + "},"
           R"({"name":"VoiceController-linux-x86_64.AppImage","browser_download_url":")" + a + R"(VoiceController-linux-x86_64.AppImage")" + digest('e') + "},"
           R"({"name":"VoiceController-linux-aarch64.AppImage","browser_download_url":")" + a + R"(VoiceController-linux-aarch64.AppImage")" + digest('f') + "},"
           R"({"name":"VoiceController-linux-x86_64.tar.gz","browser_download_url":")" + a + R"(VoiceController-linux-x86_64.tar.gz"},)"
           R"({"name":"SHA256SUMS","browser_download_url":")" + a + R"(SHA256SUMS"}]})";
}

std::string sums_file() {
    return hx('e') + "  VoiceController-linux-x86_64.AppImage\n" + hx('f') + "  VoiceController-linux-aarch64.AppImage\n" +
           hx('b') + "  VoiceController-macos-arm64.zip\n" + hx('c') + "  VoiceController-macos-x86_64.zip\n" +
           hx('9') + "  VoiceController-macos-arm64.dmg\n";
}

}  // namespace

TEST(updater_asset_names_per_os_and_arch) {
    CHECK(asset_name_for(TargetOs::Windows, "x86_64") == "VoiceController.exe");
    CHECK(asset_name_for(TargetOs::Windows, "arm64") == "VoiceController.exe");
    CHECK(asset_name_for(TargetOs::Windows, "") == "VoiceController.exe");
    CHECK(asset_name_for(TargetOs::MacOS, "arm64") == "VoiceController-macos-arm64.zip");
    CHECK(asset_name_for(TargetOs::MacOS, "aarch64") == "VoiceController-macos-arm64.zip");
    CHECK(asset_name_for(TargetOs::MacOS, "x86_64") == "VoiceController-macos-x86_64.zip");
    CHECK(asset_name_for(TargetOs::MacOS, "amd64") == "VoiceController-macos-x86_64.zip");
    CHECK(asset_name_for(TargetOs::Linux, "x86_64") == "VoiceController-linux-x86_64.AppImage");
    CHECK(asset_name_for(TargetOs::Linux, "amd64") == "VoiceController-linux-x86_64.AppImage");
    CHECK(asset_name_for(TargetOs::Linux, "x64") == "VoiceController-linux-x86_64.AppImage");
    CHECK(asset_name_for(TargetOs::Linux, "aarch64") == "VoiceController-linux-aarch64.AppImage");
    CHECK(asset_name_for(TargetOs::Linux, "arm64") == "VoiceController-linux-aarch64.AppImage");
    CHECK(asset_name_for(TargetOs::Linux, "mips").empty());
    CHECK(asset_name_for(TargetOs::MacOS, "riscv64").empty());
    CHECK(checksum_asset_name(TargetOs::Windows) == "VoiceController.exe.sha256");
    CHECK(checksum_asset_name(TargetOs::MacOS) == "SHA256SUMS");
    CHECK(checksum_asset_name(TargetOs::Linux) == "SHA256SUMS");
}

TEST(updater_pick_asset_windows) {
    auto p = pick_asset(release_json(true), TargetOs::Windows, "x86_64");
    CHECK(p.found && p.name == "VoiceController.exe");
    CHECK(p.url == "https://github.com/MurderBot1/VoiceController/releases/download/v0.1.12/VoiceController.exe");
    CHECK(p.digest == hx('a') && p.sha256 == hx('a'));
    CHECK(p.sha_url.find("VoiceController.exe.sha256") != std::string::npos);
}

TEST(updater_pick_asset_macos) {
    auto arm = pick_asset(release_json(true), TargetOs::MacOS, "arm64");
    CHECK(arm.found && arm.name == "VoiceController-macos-arm64.zip");
    CHECK(arm.url.find("/v0.1.12/VoiceController-macos-arm64.zip") != std::string::npos);
    CHECK(arm.digest == hx('b') && arm.sha256 == hx('b'));
    CHECK(arm.sha_url.find("/SHA256SUMS") != std::string::npos);

    auto alias = pick_asset(release_json(true), TargetOs::MacOS, "aarch64");
    CHECK(alias.found && alias.name == "VoiceController-macos-arm64.zip");

    auto x64 = pick_asset(release_json(true), TargetOs::MacOS, "x86_64");
    CHECK(x64.found && x64.name == "VoiceController-macos-x86_64.zip");
    CHECK(x64.digest == hx('c') && x64.sha256 == hx('c'));

    CHECK(!pick_asset(release_json(true), TargetOs::MacOS, "ppc64").found);
}

TEST(updater_pick_asset_linux) {
    auto x64 = pick_asset(release_json(true), TargetOs::Linux, "x86_64");
    CHECK(x64.found && x64.name == "VoiceController-linux-x86_64.AppImage");
    CHECK(x64.digest == hx('e') && x64.sha256 == hx('e'));
    CHECK(x64.sha_url.find("/SHA256SUMS") != std::string::npos);

    auto arm = pick_asset(release_json(true), TargetOs::Linux, "aarch64");
    CHECK(arm.found && arm.name == "VoiceController-linux-aarch64.AppImage");
    CHECK(arm.digest == hx('f') && arm.sha256 == hx('f'));

    auto alias = pick_asset(release_json(true), TargetOs::Linux, "arm64");
    CHECK(alias.found && alias.name == "VoiceController-linux-aarch64.AppImage");

    // Never picks the .tar.gz / .dmg extras.
    CHECK(x64.name.find(".tar.gz") == std::string::npos && arm.name.find(".tar.gz") == std::string::npos);
    CHECK(!pick_asset(release_json(true), TargetOs::Linux, "armv7l").found);
}

TEST(updater_pick_asset_checksum_from_sums_file) {
    // No GitHub digest: sha256 comes from SHA256SUMS.
    auto p = pick_asset(release_json(false), TargetOs::Linux, "x86_64", sums_file());
    CHECK(p.found && p.name == "VoiceController-linux-x86_64.AppImage");
    CHECK(p.digest.empty());
    CHECK(p.sha256 == hx('e'));

    auto mac = pick_asset(release_json(false), TargetOs::MacOS, "arm64", sums_file());
    CHECK(mac.found && mac.sha256 == hx('b'));

    // Checksum file present but the target arch is missing from it: asset still found, sha256 unknown.
    auto missing = pick_asset(release_json(false), TargetOs::Linux, "x86_64", hx('e') + "  VoiceController-linux-aarch64.AppImage\n");
    CHECK(missing.found && missing.sha256.empty());

    // Digest and checksum file agree: accepted.
    auto agree = pick_asset(release_json(true), TargetOs::Linux, "aarch64", sums_file());
    CHECK(agree.found && agree.sha256 == hx('f'));

    // Digest and checksum file disagree: rejected.
    auto conflict = pick_asset(release_json(true), TargetOs::Linux, "x86_64", hx('1') + "  VoiceController-linux-x86_64.AppImage\n");
    CHECK(!conflict.found);
}

TEST(updater_pick_asset_rejects_bad_releases) {
    CHECK(!pick_asset("not json", TargetOs::Linux, "x86_64").found);
    CHECK(!pick_asset(R"({"tag_name":"v9.9.9","draft":true,"assets":[{"name":"VoiceController-linux-x86_64.AppImage","browser_download_url":"u"}]})",
                      TargetOs::Linux, "x86_64").found);
    CHECK(!pick_asset(R"({"tag_name":"v9.9.9","assets":[{"name":"other.zip","browser_download_url":"u"}]})", TargetOs::Linux, "x86_64").found);
    CHECK(!pick_asset(R"({"tag_name":"v9.9.9","assets":[{"name":"VoiceController-linux-x86_64.AppImage","browser_download_url":""}]})",
                      TargetOs::Linux, "x86_64").found);
    CHECK(!pick_asset(R"({"tag_name":"v9.9.9"})", TargetOs::Windows, "x86_64").found);
    // A Windows-only release has no asset for unix targets.
    std::string win_only = R"({"tag_name":"v9.9.9","assets":[{"name":"VoiceController.exe","browser_download_url":"https://x/VoiceController.exe"}]})";
    CHECK(pick_asset(win_only, TargetOs::Windows, "x86_64").found);
    CHECK(!pick_asset(win_only, TargetOs::MacOS, "arm64").found);
    CHECK(!pick_asset(win_only, TargetOs::Linux, "x86_64").found);
}

TEST(updater_parse_sha256_file_and_sums) {
    std::string h(64, 'a');
    CHECK(parse_sha256_file(h + "  VoiceController.exe\r\n") == h);
    CHECK(parse_sha256_file("\n  " + std::string(64, 'B') + "  x\n") == std::string(64, 'b'));
    CHECK(parse_sha256_file("ABC").empty());
    CHECK(parse_sha256_file("").empty());

    std::string sums = hx('1') + "  voicecontroller\n" + hx('2') + " *VoiceController-linux-arm64.AppImage\n";
    CHECK(parse_sha256_sums(sums, "VoiceController-linux-arm64.AppImage") == hx('2'));
    CHECK(parse_sha256_sums(sums, "missing.bin").empty());
    CHECK(parse_sha256_sums(sums, "").empty());
    CHECK(parse_sha256_sums("SHA256 (VoiceController-macos-x86_64.zip) = " + std::string(64, 'C') + "\n",
                            "VoiceController-macos-x86_64.zip") == hx('c'));
    // Exact name match: an x86_64 entry must not satisfy an aarch64 request.
    CHECK(parse_sha256_sums(hx('3') + "  VoiceController-linux-x86_64.AppImage\n",
                            "VoiceController-linux-aarch64.AppImage").empty());
    CHECK(parse_sha256_sums("garbage line\n" + hx('4') + "  a\n", "a") == hx('4'));
}

TEST(updater_parse_release_uses_host_asset) {
    // parse_release is implemented in vc_core / vc_unix_platform, not vc_portable_core; only verify the pure
    // selection helpers here and that host detection yields a valid asset name on every supported build host.
    CHECK(!host_arch().empty());
    CHECK(!asset_name_for(host_os(), host_arch()).empty());
    CHECK(asset_name_for(TargetOs::Windows, host_arch()).size() > 0);
}

TEST(updater_update_target_for) {
    CHECK(update_target_for(TargetOs::MacOS, "/Applications/VoiceController.app/Contents/MacOS/voicecontroller", "") ==
          fs::path("/Applications/VoiceController.app"));
    CHECK(update_target_for(TargetOs::MacOS, "/Users/a/Applications/My Tools/VoiceController.app/Contents/MacOS/voicecontroller", "") ==
          fs::path("/Users/a/Applications/My Tools/VoiceController.app"));
    CHECK(update_target_for(TargetOs::MacOS, "/opt/vc/voicecontroller", "") == fs::path("/opt/vc/voicecontroller"));
    CHECK(update_target_for(TargetOs::Linux, "/usr/bin/voicecontroller", "/home/a/Downloads/VoiceController-linux-x86_64.AppImage") ==
          fs::path("/home/a/Downloads/VoiceController-linux-x86_64.AppImage"));
    CHECK(update_target_for(TargetOs::Linux, "/usr/bin/voicecontroller", "") == fs::path("/usr/bin/voicecontroller"));
    CHECK(update_target_for(TargetOs::Windows, "C:/App/VoiceController.exe", "") == fs::path("C:/App/VoiceController.exe"));
}
