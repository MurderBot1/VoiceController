// File and system tools (Windows). Only scratch files and a child process started here are touched.
#include <windows.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

#include "test.h"
#include "tools/builtin.h"
#include "tools/file_ops.h"
#include "tools/registry.h"
#include "tools/timers.h"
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

TEST(timers_fire_list_and_cancel) {
    static std::atomic<int> fired{0};
    tools::timers::set_notifier([](const std::string&, const std::string& text) {
        if (text == "unit reminder") ++fired;
    });
    const int keep = tools::timers::add(60000, "later");
    tools::timers::add(30, "unit reminder");
    for (int i = 0; i < 100 && !fired; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(fired == 1);
    CHECK(tools::timers::list().size() == 1);
    CHECK(tools::timers::cancel(keep));
    CHECK(!tools::timers::cancel(keep));
    CHECK(tools::timers::list().empty());
    CHECK(call("set_timer", {{"minutes", 0}}).find("Error") == 0);
    CHECK(call("cancel_timer", {{"id", 99999}}).find("Error") == 0);
    tools::timers::set_notifier(nullptr);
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
    CHECK(tools::clean_console_output("   -\r   \\\r  \r\nName Id\r\n  50%\r100% done\n") == "Name Id\n100% done");
}
