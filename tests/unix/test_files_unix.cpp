// macOS/Linux file tools. Everything happens in a scratch folder this test creates (under HOME, so the Trash works).
// The clipboard round trip runs only on CI, never on somebody's desktop.
#ifndef _WIN32

#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "test.h"
#include "tools/builtin.h"
#include "tools/file_ops.h"
#include "tools/file_platform.h"
#include "tools/registry.h"
#include "util.h"

using namespace vc;
using vc::tools::json;
namespace fs = std::filesystem;
namespace ops = vc::tools::fileops;

namespace {

tools::Registry& files_reg() {
    static tools::Registry r = [] {
        tools::Registry x;
        tools::register_file_manage_tools(x);
        return x;
    }();
    return r;
}
std::string call(const char* tool, const json& a) {
    auto* t = files_reg().find(tool);
    return t ? t->run(a) : "MISSING TOOL";
}
bool asks(const char* tool, const json& a) {
    auto* t = files_reg().find(tool);
    return t && t->tier == tools::Tier::Confirm && !(t->auto_approve && t->auto_approve(a));
}
void put(const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; }
std::string slurp(const fs::path& p) {
    std::string s;
    read_text_file(p, s);
    return s;
}
fs::path scratch() {
    const fs::path d = ops::known_folder_path("home") / ("vc_files_test_" + std::to_string((long)getpid()));
    fs::remove_all(d);
    fs::create_directories(d);
    return fs::canonical(d);
}

}  // namespace

TEST(unix_file_tools_have_the_windows_names_and_tiers) {
    for (const char* n : {"create_folder", "zip_files", "unzip_file"}) {
        const auto* t = files_reg().find(n);
        CHECK(t && t->tier == tools::Tier::Moderate);
    }
    for (const char* n : {"move_files", "copy_files", "rename_file", "open_path", "delete_to_recycle_bin", "organize_folder"}) {
        const auto* t = files_reg().find(n);
        CHECK(t && t->tier == tools::Tier::Confirm);
    }
}

TEST(unix_paths_are_checked) {
    std::string e;
    const fs::path home = ops::known_folder_path("home");
    CHECK(ops::resolve_path("relative/file.txt", e).empty());
    CHECK(ops::resolve_path("~/x/y/", e) == home / "x" / "y");
    CHECK(ops::resolve_path("documents\\a.txt", e) == ops::known_folder_path("documents") / "a.txt");
    CHECK(ops::resolve_path("/tmp/vc-no-such-thing/*.txt", e).empty());
    CHECK(ops::resolve_path("/tmp/a/../b", e) == fs::path("/tmp/b"));

    CHECK(ops::in_system_area("/usr/bin/env"));
    CHECK(ops::in_system_area("/etc/hosts"));
    CHECK(!ops::in_system_area(home / "notes.txt"));
    CHECK(ops::is_protected_item("/") && ops::is_protected_item(home) && ops::is_protected_item(ops::known_folder_path("downloads")));
    CHECK(!ops::is_protected_item(home / "some-file-of-mine"));
    CHECK(ops::is_inside("/a/b/c", "/a/b") && !ops::is_inside("/a/bc", "/a/b"));

    CHECK(ops::is_executable_type("x.sh") && ops::is_executable_type("Thing.app") && ops::is_executable_type("x.desktop"));
    CHECK(!ops::is_executable_type("x.txt"));
    CHECK(ops::is_risky_destination(home / ".bashrc"));
    CHECK(ops::is_risky_destination(home / ".config" / "autostart" / "x.txt"));
    CHECK(!ops::is_risky_destination(home / "notes.txt"));
}

TEST(unix_move_copy_rename_never_overwrite) {
    const fs::path d = scratch();
    CHECK(call("create_folder", {{"path", (d / "in").string()}}).rfind("Created ", 0) == 0);
    put(d / "a.txt", "a");
    put(d / "in" / "a.txt", "keep");
    CHECK(call("move_files", {{"sources", {(d / "a.txt").string()}}, {"destination", (d / "in").string()}}).find("already exists") != std::string::npos);
    CHECK(slurp(d / "in" / "a.txt") == "keep" && fs::exists(d / "a.txt"));
    CHECK(ops::move_item(d / "a.txt", d / "in" / "b.txt").empty() && slurp(d / "in" / "b.txt") == "a" && !fs::exists(d / "a.txt"));
    CHECK(!ops::copy_item(d / "in" / "b.txt", d / "in" / "a.txt").empty() && slurp(d / "in" / "a.txt") == "keep");
    CHECK(call("rename_file", {{"path", (d / "in" / "b.txt").string()}, {"new_name", "c.txt"}}) == "Renamed to c.txt");
    CHECK(call("rename_file", {{"path", (d / "in" / "c.txt").string()}, {"new_name", "a.txt"}}).rfind("Error", 0) == 0);
    CHECK(call("rename_file", {{"path", (d / "in" / "c.txt").string()}, {"new_name", "../c.txt"}}).rfind("Error", 0) == 0);

    // Folders are copied with their links as links.
    fs::create_symlink("a.txt", d / "in" / "link");
    CHECK(ops::copy_item(d / "in", d / "copy").empty() && fs::is_symlink(d / "copy" / "link"));
    CHECK(!ops::copy_item(d / "in", d / "in" / "inside").empty());

    CHECK(!asks("copy_files", {{"sources", {(d / "in" / "a.txt").string()}}, {"destination", (d / "new.txt").string()}}));
    CHECK(asks("copy_files", {{"sources", {(d / "in" / "a.txt").string()}}, {"destination", (d / "new.sh").string()}}));
    CHECK(asks("move_files", {{"sources", {(d / "in").string()}}, {"destination", (d / "moved").string()}}));
    fs::remove_all(d);
}

TEST(unix_zip_and_unzip) {
    const fs::path d = scratch();
    fs::create_directories(d / "stuff" / "sub");
    put(d / "stuff" / "sub" / "h\xc3\xa9llo \xe2\x98\x83.txt", "snow");
    put(d / "stuff" / "what? a:b.txt", "odd names are fine here");
    put(d / "outside.txt", "secret");
    fs::create_symlink("../outside.txt", d / "stuff" / "link");
    CHECK(mkfifo((d / "stuff" / "pipe").c_str(), 0600) == 0);  // must not hang

    const std::string made = call("zip_files", {{"sources", {(d / "stuff").string()}}});
    CHECK(made == "Created " + (d / "stuff.zip").string());
    CHECK(call("zip_files", {{"sources", {(d / "stuff").string()}}, {"destination", (d / "stuff.zip").string()}}).rfind("Error", 0) == 0);
    const std::string listed = call("unzip_file", {{"archive", (d / "stuff.zip").string()}, {"list_only", true}});
    CHECK(listed.rfind("2 file(s)", 0) == 0);

    const std::string out = call("unzip_file", {{"archive", (d / "stuff.zip").string()}});
    CHECK(out.rfind("Extracted to ", 0) == 0);  // "stuff" exists, so "stuff (2)"
    const fs::path got = d / "stuff (2)" / "stuff";
    CHECK(slurp(got / "sub" / "h\xc3\xa9llo \xe2\x98\x83.txt") == "snow");
    CHECK(fs::exists(got / "what? a:b.txt") && !fs::exists(got / "link"));
    CHECK(call("unzip_file", {{"archive", (d / "stuff.zip").string()}, {"destination", (d / "stuff").string()}}).find("not empty") !=
          std::string::npos);
    fs::remove_all(d);
}

TEST(unix_open_path_asks_before_anything_that_runs) {
    const fs::path d = scratch();
    put(d / "note.txt", "x");
    put(d / "tool", "#!/bin/sh\n");
    chmod((d / "tool").c_str(), 0755);
    put(d / "start.desktop", "[Desktop Entry]\n");
    fs::create_directories(d / "Thing.app");
    fs::create_symlink("tool", d / "innocent.txt");
    CHECK(!asks("open_path", {{"path", d.string()}}));
    CHECK(!asks("open_path", {{"path", (d / "note.txt").string()}}));
    for (const char* n : {"tool", "start.desktop", "Thing.app", "innocent.txt"}) CHECK(asks("open_path", {{"path", (d / n).string()}}));
    CHECK(call("open_path", {{"path", (d / "missing").string()}}).find("not found") != std::string::npos);
    fs::remove_all(d);
}

TEST(unix_delete_goes_to_the_trash) {
    const fs::path d = scratch();
    const std::string name = "vc-trash-test-" + std::to_string((long)getpid()) + ".txt";
    put(d / name, "bye");
    CHECK(asks("delete_to_recycle_bin", {{"sources", {(d / name).string()}}}));
    CHECK(call("delete_to_recycle_bin", {{"sources", {ops::known_folder_path("home").string()}}}).find("protected") != std::string::npos);
    CHECK(call("delete_to_recycle_bin", {{"sources", {"/etc/hosts"}}}).find("protected") != std::string::npos);
    const std::string r = call("delete_to_recycle_bin", {{"sources", {(d / name).string()}}});
    if (r != "Moved 1 item(s) to the Trash") std::printf("  %s\n", r.c_str());
    CHECK(r == "Moved 1 item(s) to the Trash" && !fs::exists(d / name));
#ifndef __APPLE__
    // Take the scratch file out of the Trash again.
    const char* data = std::getenv("XDG_DATA_HOME");
    const fs::path trash = (data && *data ? fs::path(data) : ops::known_folder_path("home") / ".local/share") / "Trash";
    CHECK(fs::remove(trash / "files" / name));
    fs::remove(trash / "info" / (name + ".trashinfo"));
#endif
    fs::remove_all(d);
}

TEST(unix_organize_folder) {
    const fs::path d = scratch();
    put(d / "a.png", "1");
    put(d / "b.pdf", "2");
    put(d / "setup.dmg", "3");
    put(d / "unknown.xyz", "4");
    put(d / ".hidden.png", "5");
    fs::create_symlink("a.png", d / "shortcut.png");
    CHECK(!asks("organize_folder", {{"folder", d.string()}}));
    CHECK(asks("organize_folder", {{"folder", d.string()}, {"apply", true}}));
    CHECK(call("organize_folder", {{"folder", d.string()}}).rfind("Preview", 0) == 0 && fs::exists(d / "a.png"));
    CHECK(call("organize_folder", {{"folder", d.string()}, {"apply", true}}) == "Moved 3 of 3 file(s)");
    CHECK(fs::exists(d / "Images" / "a.png") && fs::exists(d / "Documents" / "b.pdf") && fs::exists(d / "Installers" / "setup.dmg"));
    CHECK(fs::exists(d / "unknown.xyz") && fs::exists(d / ".hidden.png"));
    CHECK(!ops::plan_organise(ops::known_folder_path("home")).error.empty());
    CHECK(!ops::plan_organise("/usr/lib").error.empty());
    CHECK(!ops::plan_organise(ops::known_folder_path("home") / ".config").error.empty() ||
          !fs::is_directory(ops::known_folder_path("home") / ".config"));
    fs::create_directories(d / ".git");
    CHECK(ops::plan_organise(d).error.find(".git") != std::string::npos);
    fs::remove_all(d);
}

TEST(unix_clipboard_round_trip_on_ci) {
    if (!std::getenv("CI")) return;  // never touch a real desktop's clipboard
#ifndef __APPLE__
    if (!std::getenv("DISPLAY")) return;
#endif
    const std::string text = "voicecontroller \xc3\xa9\xe2\x98\x83 test";
    std::string error, got;
    CHECK(tools::fileplatform::write_clipboard(text, error));
    CHECK(tools::fileplatform::read_clipboard(got, error) && got == text);
    const std::string big(20000, 'z');
    CHECK(tools::fileplatform::write_clipboard(big, error));
    got.clear();
    CHECK(tools::fileplatform::read_clipboard(got, error) && got == big);
}

#endif  // !_WIN32
