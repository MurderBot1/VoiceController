#include <chrono>
#include <filesystem>

#include "platform/process.h"
#include "test.h"
#include "util.h"

using namespace vc;
using platform::ProcessOptions;
using platform::run_process;

namespace {
#ifdef _WIN32
std::vector<std::string> shell_cmd(const std::string&, const std::string& ps) {
    return {"powershell", "-NoProfile", "-NonInteractive", "-Command", ps};
}
#else
std::vector<std::string> shell_cmd(const std::string& sh, const std::string&) { return {"/bin/sh", "-c", sh}; }
#endif
}  // namespace

TEST(process_captures_output_and_exit_code) {
    auto r = run_process(shell_cmd("echo hello; exit 3", "Write-Output hello; exit 3"));
    CHECK(r.started);
    CHECK(!r.timed_out);
    CHECK(r.exit_code == 3);
    CHECK(r.output.find("hello") != std::string::npos);
}

TEST(process_missing_executable_reports_not_started) {
    auto r = run_process({"vc_definitely_not_a_real_program_xyz"});
    CHECK(!r.started);
    CHECK(!r.error.empty());
    auto e = run_process({});
    CHECK(!e.started);
}

TEST(process_passes_stdin) {
    ProcessOptions o;
    o.stdin_data = "line one\nline two";
    auto r = run_process(shell_cmd("cat", "[Console]::In.ReadToEnd()"), o);
    CHECK(r.started && r.exit_code == 0);
    CHECK(r.output.find("line one") != std::string::npos);
    CHECK(r.output.find("line two") != std::string::npos);
}

TEST(process_timeout_kills_child) {
    ProcessOptions o;
    o.timeout_ms = 800;
    auto t0 = std::chrono::steady_clock::now();
    auto r = run_process(shell_cmd("sleep 30", "Start-Sleep -Seconds 30"), o);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(r.started);
    CHECK(r.timed_out);
    CHECK(ms < 15000);
}

TEST(process_truncates_output) {
    ProcessOptions o;
    o.max_output = 100;
    o.timeout_ms = 30000;
    auto r = run_process(shell_cmd("head -c 5000 /dev/zero | tr '\\0' x", "Write-Output ('x' * 5000)"), o);
    CHECK(r.started);
    CHECK(r.output.size() == 100);
}

TEST(process_env_and_cwd) {
    auto dir = std::filesystem::temp_directory_path() / "vc_proc_cwd_test";
    std::filesystem::create_directories(dir);
    ProcessOptions o;
    o.env = {{"VC_TEST_ENV", "env-value-42"}};
    o.working_dir = narrow(dir.wstring());
    auto r = run_process(shell_cmd("echo $VC_TEST_ENV; pwd", "Write-Output $env:VC_TEST_ENV; (Get-Location).Path"), o);
    CHECK(r.started);
    CHECK(r.output.find("env-value-42") != std::string::npos);
    CHECK(r.output.find("vc_proc_cwd_test") != std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST(process_hostile_arguments_stay_separate) {
    // A tiny script that prints its argument count and each argument in brackets; no cmd.exe involved.
    auto dir = std::filesystem::temp_directory_path() / "vc_proc_args_test";
    std::filesystem::create_directories(dir);
#ifdef _WIN32
    auto script = dir / "args.ps1";
    write_text_file(script, "Write-Output \"N=$($args.Count)\"; foreach ($a in $args) { Write-Output \"[$a]\" }");
    std::vector<std::string> argv = {"powershell", "-NoProfile", "-NonInteractive", "-File", narrow(script.wstring())};
#else
    std::vector<std::string> argv = {"/bin/sh", "-c", "echo N=$#; for a in \"$@\"; do echo \"[$a]\"; done", "sh"};
#endif
    argv.push_back("a b; c & d");
    argv.push_back("say \"hi\" | more");
    argv.push_back("back\\slash\\");
    argv.push_back("$(whoami) `id` %PATH%");
    auto r = run_process(argv);
    CHECK(r.started);
    CHECK(r.output.find("N=4") != std::string::npos);
    CHECK(r.output.find("[a b; c & d]") != std::string::npos);
    CHECK(r.output.find("[say \"hi\" | more]") != std::string::npos);
    CHECK(r.output.find("[back\\slash\\]") != std::string::npos);
    CHECK(r.output.find("[$(whoami) `id` %PATH%]") != std::string::npos);
    std::filesystem::remove_all(dir);
}
