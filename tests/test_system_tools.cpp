// File and system tools (Windows). Only scratch files and a child process started here are touched.
#include <windows.h>
#include <miniz.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

#include "test.h"
#include "tools/builtin.h"
#include "tools/file_ops.h"
#include "tools/registry.h"
#include "tools/archive.h"
#include "tools/zip_archive.h"
#include "util.h"

using namespace vc;
using vc::tools::json;
namespace fs = std::filesystem;
namespace ops = vc::tools::fileops;

namespace {

tools::Registry& sys_reg() {
    static tools::Registry r = [] {
        tools::Registry x;
        tools::register_builtin_tools(x);
        return x;
    }();
    return r;
}
std::string call(const char* tool, const json& a) {
    auto* t = sys_reg().find(tool);
    return t ? t->run(a) : "MISSING TOOL";
}
bool asks(const char* tool, const json& a) {
    auto* t = sys_reg().find(tool);
    return t && t->tier == tools::Tier::Confirm && !(t->auto_approve && t->auto_approve(a));
}
std::string u8(const fs::path& p) { return narrow(p.wstring()); }
void put(const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; }
std::string slurp(const fs::path& p) {
    std::string s;
    read_text_file(p, s);
    return s;
}
fs::path scratch(const wchar_t* name) {
    fs::path d = fs::temp_directory_path() / (std::wstring(L"vc_") + name + L"_" + std::to_wstring(GetCurrentProcessId()));
    fs::remove_all(d);
    fs::create_directories(d);
    return fs::canonical(d);
}

}  // namespace

TEST(file_paths_are_checked) {
    std::string e;
    CHECK(ops::resolve_path("relative\\file.txt", e).empty());
    CHECK(ops::resolve_path("C:\\temp\\*.txt", e).empty());
    CHECK(ops::resolve_path("\\\\?\\C:\\Windows", e).empty());
    CHECK(ops::resolve_path("C:\\Windows.\\x", e).empty());
    CHECK(ops::resolve_path("downloads\\a.txt", e) == ops::known_folder_path("downloads") / "a.txt");
    CHECK(ops::is_protected_item("C:\\"));
    CHECK(ops::is_protected_item("C:\\Windows\\System32\\drivers"));
    CHECK(ops::is_protected_item("c:\\PROGRA~1"));
    CHECK(ops::is_protected_item(ops::known_folder_path("documents")));
    CHECK(ops::is_protected_item(ops::known_folder_path("~")));
    CHECK(!ops::is_protected_item(ops::known_folder_path("documents") / "some file.txt"));
    CHECK(ops::is_inside("C:\\a\\b", "c:\\A"));
    CHECK(!ops::is_inside("C:\\ab", "C:\\a"));
}

TEST(file_move_copy_rename_never_overwrite) {
    fs::path d = scratch(L"move");
    fs::create_directory(d / "sub");
    put(d / "a.txt", "A");
    put(d / "sub" / "a.txt", "OLD");
    CHECK(call("move_files", {{"sources", {u8(d / "a.txt")}}, {"destination", u8(d / "sub")}}).find("Error") == 0);
    CHECK(call("copy_files", {{"sources", {u8(d / "a.txt")}}, {"destination", u8(d / "sub")}}).find("Error") == 0);
    CHECK(slurp(d / "sub" / "a.txt") == "OLD" && fs::exists(d / "a.txt"));
    put(d / "b.txt", "B");
    CHECK(call("rename_file", {{"path", u8(d / "a.txt")}, {"new_name", "b.txt"}}).find("Error") == 0);
    CHECK(slurp(d / "b.txt") == "B");
    CHECK(call("rename_file", {{"path", u8(d / "a.txt")}, {"new_name", "A.txt"}}).find("Renamed") == 0);
    CHECK(call("rename_file", {{"path", u8(d / "A.txt")}, {"new_name", "..\\x.txt"}}).find("Error") == 0);
    CHECK(call("create_folder", {{"path", u8(d / "new")}}).find("Created") == 0);
    CHECK(call("copy_files", {{"sources", {u8(d / "sub")}}, {"destination", u8(d / "new")}}).find("Copied") == 0);
    CHECK(slurp(d / "new" / "sub" / "a.txt") == "OLD");
    CHECK(call("copy_files", {{"sources", {u8(d / "new")}}, {"destination", u8(d / "new" / "sub")}}).find("Error") == 0);
    CHECK(call("move_files", {{"sources", {u8(d / "b.txt")}}, {"destination", u8(d / "new" / "c.txt")}}).find("Moved") == 0);
    CHECK(slurp(d / "new" / "c.txt") == "B" && !fs::exists(d / "b.txt"));
    fs::remove_all(d);
}

TEST(file_tool_confirmation_rules) {
    fs::path d = scratch(L"ask");
    put(d / "a.txt", "A");
    put(d / "b.txt", "B");
    put(d / "run.bat", "@echo off");
    const std::string a = u8(d / "a.txt"), b = u8(d / "b.txt");
    CHECK(!asks("move_files", {{"sources", {a}}, {"destination", u8(d / "c.txt")}}));
    CHECK(asks("move_files", {{"sources", {a, b}}, {"destination", u8(d)}}));
    CHECK(asks("copy_files", {{"sources", {u8(d)}}, {"destination", u8(d) + "_copy"}}));
    CHECK(asks("copy_files", {{"sources", {a}}, {"destination", u8(d / "c.ps1")}}));
    CHECK(asks("rename_file", {{"path", a}, {"new_name", "a.exe"}}));
    CHECK(!asks("open_path", {{"path", a}}));
    CHECK(asks("open_path", {{"path", u8(d / "run.bat")}}));
    CHECK(asks("delete_to_recycle_bin", {{"sources", {a}}}));
    CHECK(!asks("organize_folder", {{"folder", u8(d)}}));
    CHECK(asks("organize_folder", {{"folder", u8(d)}, {"apply", true}}));
    CHECK(asks("end_process", {{"name", "x.exe"}}));
    CHECK(asks("winget_install", {{"id", "a.b"}}));
    CHECK(asks("winget_update", {{"all", true}}));
    CHECK(asks("power_action", {{"action", "shutdown"}}));
    CHECK(!asks("power_action", {{"action", "cancel"}}));
    CHECK(asks("set_radio", {{"radio", "wifi"}, {"on", false}}));
    CHECK(!asks("set_radio", {{"radio", "wifi"}, {"on", true}}));
    fs::remove_all(d);
}

TEST(organise_previews_then_moves_without_overwriting) {
    fs::path d = scratch(L"organise");
    put(d / "p.JPG", "new");
    put(d / "r.pdf", "pdf");
    put(d / "half.crdownload", "x");
    put(d / "mystery.xyz", "x");
    fs::create_directory(d / "Images");
    put(d / "Images" / "p.JPG", "existing");
    auto preview = call("organize_folder", {{"folder", u8(d)}});
    CHECK(preview.find("Preview") == 0 && preview.find("2 file(s)") != std::string::npos);
    CHECK(fs::exists(d / "p.JPG") && fs::exists(d / "r.pdf"));
    CHECK(call("organize_folder", {{"folder", u8(d)}, {"apply", true}}).find("Moved 2 of 2") == 0);
    CHECK(slurp(d / "Images" / "p.JPG") == "existing");
    CHECK(slurp(d / "Images" / "p (2).JPG") == "new");
    CHECK(fs::exists(d / "Documents" / "r.pdf") && fs::exists(d / "half.crdownload") && fs::exists(d / "mystery.xyz"));
    fs::create_directory(d / ".git");
    CHECK(!ops::plan_organise(d).error.empty());
    CHECK(!ops::plan_organise("C:\\Windows").error.empty());
    CHECK(!ops::plan_organise(ops::known_folder_path("~")).error.empty());
    fs::remove_all(d);
}

TEST(zip_and_unzip_roundtrip) {
    fs::path d = scratch(L"zip");
    fs::create_directory(d / "stuff");
    put(d / "stuff" / "one.txt", "1");
    put(d / "-dash @at.txt", "2");
    const std::string zip = u8(d / "out.zip");
    auto made = call("zip_files", {{"sources", {u8(d / "stuff"), u8(d / "-dash @at.txt")}}, {"destination", zip}});
    CHECK(made.find("Created") == 0);
    CHECK(call("zip_files", {{"sources", {u8(d / "stuff")}}, {"destination", zip}}).find("already exists") != std::string::npos);
    CHECK(call("unzip_file", {{"archive", zip}, {"destination", u8(d / "x")}}).find("Extracted") == 0);
    CHECK(slurp(d / "x" / "stuff" / "one.txt") == "1" && slurp(d / "x" / "-dash @at.txt") == "2");
    CHECK(call("unzip_file", {{"archive", zip}, {"destination", u8(d / "x")}}).find("not empty") != std::string::npos);
    CHECK(call("unzip_file", {{"archive", zip}}).find("Extracted") == 0);  // default: new folder "out"
    CHECK(fs::exists(d / "out" / "stuff" / "one.txt"));
    fs::remove_all(d);
}

namespace {
// A zip holding exactly these entry names (names a normal zipper would refuse to write).
fs::path make_zip(const fs::path& at, const std::vector<std::pair<std::string, std::string>>& entries) {
    mz_zip_archive z{};
    CHECK(mz_zip_writer_init_heap(&z, 0, 0));
    for (auto& [name, body] : entries)
        CHECK(mz_zip_writer_add_mem(&z, name.c_str(), body.data(), body.size(), MZ_BEST_COMPRESSION));
    void* data = nullptr;
    size_t size = 0;
    CHECK(mz_zip_writer_finalize_heap_archive(&z, &data, &size));
    std::ofstream(at, std::ios::binary).write(static_cast<const char*>(data), (std::streamsize)size);
    mz_free(data);
    mz_zip_writer_end(&z);
    return at;
}
}  // namespace

namespace zip = vc::zip;
namespace arc = vc::archive;

TEST(zip_entry_names) {
    for (const wchar_t* ok : {L"a.txt", L"dir/", L"dir/sub/b", L"..a", L"com10", L"console.txt"}) CHECK(arc::safe_entry_name(ok));
    for (const wchar_t* bad : {L"", L"/etc/x", L"../x", L"a/../../x", L"a/..", L".", L"C:/x", L"a:stream", L"CON", L"nul.txt",
                               L"a/com1.log", L"trail.", L"trail ", L"a//b", L"a\\b", L"q?", L".. /x"})
        CHECK(!arc::safe_entry_name(bad));
}

TEST(zip_refuses_unsafe_archives_and_writes_nothing) {
    fs::path d = scratch(L"zipbad");
    const fs::path out = d / "out";
    for (const char* name : {"../escape.txt", "..\\escape.txt", "ok/../../escape.txt", "c:\\escape.txt"}) {
        fs::path z = make_zip(d / "bad.zip", {{"fine.txt", "1"}, {name, "2"}});
        CHECK(arc::extract(z, out).find("not safe") != std::string::npos);
        CHECK(!fs::exists(out) && !fs::exists(d / "escape.txt"));
        fs::remove(z);
    }
    fs::path twice = make_zip(d / "twice.zip", {{"a.txt", "1"}, {"A.TXT", "2"}});
    CHECK(arc::extract(twice, out).find("twice") != std::string::npos && !fs::exists(out));

    fs::path bomb = make_zip(d / "bomb.zip", {{"zeros", std::string(4 << 20, '\0')}});
    arc::Options strict;
    strict.limits.ratio_floor_bytes = 1 << 20;
    CHECK(arc::extract(bomb, out, strict).find("bomb") != std::string::npos && !fs::exists(out));
    arc::Options small;
    small.limits.max_total_bytes = 1 << 20;
    CHECK(!arc::extract(bomb, out, small).empty() && !fs::exists(out));
    arc::Options few;
    few.limits.max_entries = 1;
    CHECK(!arc::extract(twice, out, few).empty() && !fs::exists(out));

    // A failure part-way takes away only what was unpacked.
    fs::path clash = make_zip(d / "clash.zip", {{"x/first.txt", "1"}, {"n", "2"}, {"n/inside.txt", "3"}});
    fs::create_directory(out);
    CHECK(!arc::extract(clash, out).empty());
    CHECK(fs::exists(out) && fs::is_empty(out));
    put(out / "keep.txt", "mine");
    CHECK(arc::extract(bomb, out).find("not an empty folder") != std::string::npos);
    CHECK(slurp(out / "keep.txt") == "mine");

    // Creating never replaces a file.
    put(d / "taken.zip", "mine");
    CHECK(!zip::create({out}, d / "taken.zip").empty());
    CHECK(slurp(d / "taken.zip") == "mine");
    CHECK(zip::create({out}, d / "new.zip").empty());
    CHECK(arc::extract(d / "new.zip", d / "again").empty() && slurp(d / "again" / "out" / "keep.txt") == "mine");
    put(d / "junk.zip", "not a zip");
    CHECK(!arc::extract(d / "junk.zip", d / "nothing").empty());
    fs::remove_all(d);
}

TEST(processes_and_winget_validation) {
    // End only a child we started ourselves.
    wchar_t cmd[] = L"ping.exe -n 60 127.0.0.1";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    CHECK(CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
    CHECK(call("list_processes", json::object()).find("MB") != std::string::npos);
    CHECK(call("end_process", {{"pid", pi.dwProcessId}}).find("Ended 1") == 0);
    CHECK(WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    // The guards are checked as predicates only; no tool is ever pointed at a system process or folder.
    CHECK(tools::is_critical_process("lsass.exe") && tools::is_critical_process("CSRSS.EXE"));
    CHECK(!tools::is_critical_process("notepad.exe"));

    CHECK(tools::is_valid_package_id("VideoLAN.VLC"));
    CHECK(tools::is_valid_package_id("Notepad++.Notepad++"));
    CHECK(!tools::is_valid_package_id("--all"));
    CHECK(!tools::is_valid_package_id("a b"));
    CHECK(!tools::is_valid_package_id("x\" & calc"));
}

TEST(timer_tools_reject_bad_arguments) {
    // Only calls that are refused before anything is stored.
    CHECK(call("set_timer", {{"minutes", 0}}).find("Error") == 0);
    CHECK(call("set_timer", {{"minutes", 5}, {"at", "17:00"}}).find("Error") == 0);
    CHECK(call("set_timer", {{"at", "5"}}).find("Error") == 0);
    CHECK(call("set_timer", {{"on", "tomorrow"}, {"minutes", 5}}).find("Error") == 0);
    CHECK(call("set_timer", {{"seconds", 30}, {"repeat", "interval"}}).find("Error") == 0);
}
