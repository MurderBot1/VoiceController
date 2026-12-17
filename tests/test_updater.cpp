#include <filesystem>
#include <fstream>

#include "test.h"
#include "update/updater.h"
#include "util.h"

using namespace vc;
namespace fs = std::filesystem;

static const char* kRelease = R"({"tag_name":"v0.1.9","draft":false,"body":"notes","assets":[
  {"name":"VoiceController.exe","browser_download_url":"https://x/VoiceController.exe","digest":"sha256:ABCDEF"},
  {"name":"VoiceController.exe.sha256","browser_download_url":"https://x/VoiceController.exe.sha256"}]})";

TEST(updater_parses_release) {
    auto u = updater::parse_release(kRelease, "0.1.4");
    CHECK(u.available && u.version == "0.1.9" && u.tag == "v0.1.9");
    CHECK(u.exe_url == "https://x/VoiceController.exe" && u.sha_url == "https://x/VoiceController.exe.sha256");
    CHECK(u.digest == "abcdef");
}

TEST(updater_ignores_same_older_draft_and_assetless) {
    CHECK(!updater::parse_release(kRelease, "0.1.9").available);
    CHECK(!updater::parse_release(kRelease, "0.2.0").available);
    CHECK(!updater::parse_release(R"({"tag_name":"v9.9.9","draft":true,"assets":[]})", "0.1.0").available);
    CHECK(!updater::parse_release(R"({"tag_name":"v9.9.9","assets":[{"name":"other.zip","browser_download_url":"u"}]})", "0.1.0").available);
    CHECK(!updater::parse_release("not json", "0.1.0").available);
}

TEST(updater_sha_file_parsing) {
    std::string h(64, 'a');
    CHECK(updater::parse_sha256_file(h + "  VoiceController.exe\r\n") == h);
    CHECK(updater::parse_sha256_file("ABC") == "");
    CHECK(updater::parse_sha256_file("") == "");
}

static void write(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
static std::string read(const fs::path& p) { std::string s; read_text_file(p, s); return s; }

TEST(updater_swap_success_keeps_old_for_cleanup) {
    fs::path dir = fs::temp_directory_path() / "vc_updater_swap";
    fs::remove_all(dir);
    fs::create_directories(dir);
    write(dir / "app.exe", "OLD");
    write(dir / "app.exe.new", "NEW");
    std::string err;
    CHECK(updater::apply_staged(dir / "app.exe", dir / "app.exe.new", &err));
    CHECK(read(dir / "app.exe") == "NEW");
    CHECK(read(dir / "app.exe.old") == "OLD");
    fs::remove_all(dir);
}

TEST(updater_swap_rolls_back_on_failure) {
    fs::path dir = fs::temp_directory_path() / "vc_updater_rollback";
    fs::remove_all(dir);
    fs::create_directories(dir);
    write(dir / "app.exe", "OLD");
    std::string err;
    CHECK(!updater::apply_staged(dir / "app.exe", dir / "missing.new", &err));  // staged file does not exist
    CHECK(read(dir / "app.exe") == "OLD");                                    // original restored
    CHECK(!err.empty());
    fs::remove_all(dir);
}
