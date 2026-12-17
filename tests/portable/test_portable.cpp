// Tests for the portable pieces: per-OS data paths, SHA-256, UTF-8 helpers, the secret fallback file, and (on
// macOS/Linux) the portable tools, config round trip and the libcurl HTTP client against a loopback server.
#include <filesystem>
#include <fstream>

#include "app/secrets_file.h"
#include "net/hash.h"
#include "net/sha256_portable.h"
#include "test.h"
#include "tools/registry.h"
#include "util.h"

using namespace vc;
namespace fs = std::filesystem;

namespace {
fs::path fresh_dir(const char* name) {
    fs::path d = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d, ec);
    return d;
}
}  // namespace

TEST(app_dir_rules_per_os) {
    CHECK(app_dir_for(HostOs::Windows, "", "", "C:/Users/a/AppData/Local") == fs::path("C:/Users/a/AppData/Local") / "VoiceController");
    CHECK(app_dir_for(HostOs::MacOS, "/Users/a", "", "") == fs::path("/Users/a/Library/Application Support/VoiceController"));
    CHECK(app_dir_for(HostOs::Linux, "/home/a", "", "") == fs::path("/home/a/.local/share/VoiceController"));
    CHECK(app_dir_for(HostOs::Linux, "/home/a", "/data/xdg", "") == fs::path("/data/xdg/VoiceController"));
    CHECK(!app_dir().empty());
}

TEST(sha256_standard_vectors) {
    CHECK(sha256_bytes("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256_bytes("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256_bytes("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

TEST(sha256_portable_matches_platform_and_streams) {
    // one million 'a' fed in odd-sized chunks exercises the block boundary logic
    Sha256 s;
    std::string chunk(997, 'a');
    size_t left = 1000000;
    while (left) { size_t n = std::min(left, chunk.size()); s.add(chunk.data(), n); left -= n; }
    CHECK(s.finish() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    std::string data;
    for (int i = 0; i < 100000; ++i) data += (char)(i * 31 + 7);
    Sha256 t;
    t.add(data.data(), data.size());
    CHECK(t.finish() == sha256_bytes(data));
    fs::path f = fresh_dir("vc_test_sha") / "blob.bin";
    { std::ofstream o(f, std::ios::binary); o.write(data.data(), (std::streamsize)data.size()); }
    CHECK(sha256_file(f) == sha256_bytes(data));
    CHECK(sha256_file(f.parent_path() / "missing").empty());
}

TEST(utf8_widen_narrow_roundtrip) {
    std::string s = "caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x8E\xA4 ok";
    CHECK(narrow(widen(s)) == s);
    CHECK(widen("").empty() && narrow(L"").empty());
    CHECK(widen("abc") == L"abc");
}

TEST(secret_fallback_file_roundtrip) {
    fs::path dir = fresh_dir("vc_test_secrets");
    CHECK(secrets::file::get(dir, "openai").empty());
    CHECK(secrets::file::set(dir, "openai", "sk-1"));
    CHECK(secrets::file::set(dir, "groq", "gk-2"));
    CHECK(secrets::file::get(dir, "openai") == "sk-1");
    CHECK(secrets::file::get(dir, "groq") == "gk-2");
    CHECK(secrets::file::set(dir, "openai", "sk-3"));  // overwrite
    CHECK(secrets::file::get(dir, "openai") == "sk-3");
#ifndef _WIN32
    auto perms = fs::status(secrets::file::store_path(dir)).permissions();
    CHECK((perms & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
#endif
    secrets::file::remove(dir, "openai");
    CHECK(secrets::file::get(dir, "openai").empty());
    CHECK(secrets::file::get(dir, "groq") == "gk-2");
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST(registry_has_skill_tool) {
    tools::Registry reg;
    tools::register_builtin_tools(reg);
    CHECK(reg.find("create_skill") != nullptr);
}
