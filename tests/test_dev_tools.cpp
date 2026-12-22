// Developer tools: command splitting, git configuration screening, and the tools against scratch repositories.
#include <atomic>
#include <filesystem>
#include <thread>
#include <nlohmann/json.hpp>

#include "platform/process.h"
#include "test.h"
#include "tools/builtin.h"
#include "tools/dev_projects.h"
#include "util.h"

using namespace vc;
namespace fs = std::filesystem;
using vc::tools::json;

namespace {
std::string utf8(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

struct Scratch {
    fs::path root;
    tools::Registry reg;
    Scratch() {
        static std::atomic<int> n{0};
        root = fs::temp_directory_path() /
               ("vc_dev_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" + std::to_string(n++));
        fs::create_directories(root);
        dev::set_storage_path_for_tests(root / "dev_projects.json");
        tools::register_dev_tools(reg);
    }
    ~Scratch() {
        dev::set_storage_path_for_tests({});
        std::error_code ec;
        // git marks object files read-only, which stops remove_all on Windows.
        for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            fs::permissions(it->path(), fs::perms::owner_write, fs::perm_options::add, e2);
        }
        fs::remove_all(root, ec);
    }
    std::string call(const char* tool, const json& a) { return reg.find(tool)->run(a); }
};

bool git(const fs::path& dir, std::vector<std::string> args) {
    std::vector<std::string> argv = {"git", "-c", "user.name=t", "-c", "user.email=t@example.com", "-c", "commit.gpgsign=false",
                                     "-c", "init.defaultBranch=main", "-c", "core.hooksPath=.git/hooks"};
    argv.insert(argv.end(), args.begin(), args.end());
    platform::ProcessOptions o;
    o.working_dir = utf8(dir);
    auto r = platform::run_process(argv, o);
    return r.started && r.exit_code == 0;
}

bool has(const std::string& s, const char* sub) { return s.find(sub) != std::string::npos; }
}  // namespace

TEST(dev_split_command) {
    std::vector<std::string> a;
    std::string e;
    CHECK(dev::split_command("cargo  test --release", a, e) && a.size() == 3 && a[2] == "--release");
    CHECK(dev::split_command("\"C:\\Program Files\\x.exe\" 'a b' \"\"", a, e) && a.size() == 3 && a[1] == "a b" && a[2].empty());
    CHECK(!dev::split_command("npm test && del x", a, e));
    CHECK(!dev::split_command("make > out", a, e));
    CHECK(!dev::split_command("\"unclosed", a, e));
    CHECK(!dev::split_command("   ", a, e));
}

TEST(dev_risky_git_config) {
    for (const char* k : {"core.repositoryformatversion", "core.fsmonitor", "core.hookspath", "remote.origin.url",
                          "branch.feature/a.b.merge", "submodule.lib.url", "user.email", "credential.https://github.com.username"})
        CHECK(dev::config_key_is_harmless(k));
    for (const char* k : {"filter.x.clean", "filter.x.process", "hook.x.command", "credential.helper", "core.sshcommand",
                          "core.gitproxy", "core.worktree", "core.alternaterefscommand", "remote.origin.uploadpack",
                          "remote.origin.vcs", "gpg.program", "merge.x.driver", "diff.x.textconv", "url.ext::x.insteadof",
                          "submodule.lib.update", "branch.main.mergeoptions", "lfs.customtransfer.x.path", "nonsense"})
        CHECK(!dev::config_key_is_harmless(k));
    std::string out;
    for (const char* f : {"global", "filter.lfs.clean\ngit-lfs clean", "local", "core.bare\nfalse", "worktree", "filter.e.clean\nx"}) {
        out += f;
        out += '\0';
    }
    auto risky = dev::risky_config_keys(dev::parse_config_list(out));
    CHECK(risky.size() == 1 && risky[0] == "filter.e.clean");
}

TEST(dev_github_slug) {
    CHECK(dev::github_slug("https://github.com/o/r.git") == "o/r");
    CHECK(dev::github_slug("git@github.com:o/r.name") == "o/r.name");
    CHECK(dev::github_slug("ssh://git@github.com/o/r") == "o/r");
    CHECK(dev::github_slug("https://evil.example/github.com/o/r").empty());
    CHECK(dev::github_slug("https://github.com.evil.example/o/r").empty());
    CHECK(dev::github_slug("ext::sh -c x").empty());
}

TEST(dev_projects_and_commands) {
    Scratch s;
    fs::create_directories(s.root / "one");
    fs::create_directories(s.root / "two");
    CHECK(has(s.call("register_project", {{"name", "Demo"}, {"path", utf8(s.root / "one")}}), "Registered"));
    CHECK(has(s.call("register_project", {{"name", "x"}, {"path", "relative"}}), "Error"));
    CHECK(has(s.call("set_project_command", {{"project", "demo"}, {"kind", "test"}, {"command", "git --version"}}), "Saved"));
    CHECK(has(s.call("list_projects", json::object()), "test: git --version"));
    CHECK(s.reg.find("run_project_command")->tier == tools::Tier::Confirm);
    CHECK(s.reg.find("git_pull")->tier == tools::Tier::Confirm);
    CHECK(s.reg.find("set_project_command")->tier == tools::Tier::Confirm);
    CHECK(has(s.reg.find("run_project_command")->describe({{"project", "demo"}, {"kind", "test"}}), "git --version"));
    std::string out = s.call("run_project_command", {{"project", "demo"}, {"kind", "test"}});
    CHECK(has(out, "succeeded") && has(out, "git version"));
    CHECK(has(s.call("run_project_command", {{"project", "demo"}, {"kind", "build"}}), "no build command"));
    // Moving a name to another folder drops the commands approved for the old one.
    CHECK(has(s.call("register_project", {{"name", "demo"}, {"path", utf8(s.root / "two")}}), "cleared"));
    CHECK(has(s.call("run_project_command", {{"project", "demo"}, {"kind", "test"}}), "no test command"));
    CHECK(has(s.call("remove_project", {{"project", "demo"}}), "Removed"));
    CHECK(has(s.call("git_status", {{"project", "demo"}}), "no project"));
}

TEST(dev_git_tools_run_nothing_from_the_repository) {
    Scratch s;
    fs::path up = s.root / "upstream", repo = s.root / "repo";
    fs::create_directories(up);
    if (!git(up, {"init", "-q"})) { std::printf("  (git not available, skipped)\n"); return; }
    write_text_file(up / "a.txt", "one\n");
    CHECK(git(up, {"add", "."}) && git(up, {"commit", "-qm", "first commit"}));
    CHECK(git(s.root, {"clone", "-q", utf8(up), utf8(repo)}));
    write_text_file(up / "b.txt", "two\n");
    CHECK(git(up, {"add", "."}) && git(up, {"commit", "-qm", "second commit"}));

    // Hooks that would leave a marker behind if git ran them.
    std::string marker = utf8(s.root / "ran");
    for (auto& c : marker)
        if (c == '\\') c = '/';
    std::string script = "#!/bin/sh\necho x >> \"" + marker + "\"\n";
    for (const char* h : {"post-merge", "reference-transaction", "post-index-change", "post-checkout", "fsmonitor"}) {
        fs::path f = repo / ".git" / "hooks" / h;
        write_text_file(f, script);
        std::error_code ec;
        fs::permissions(f, fs::perms::owner_all, fs::perm_options::add, ec);
    }
    std::string fsm = marker.substr(0, marker.size() - 3) + "repo/.git/hooks/fsmonitor";
    CHECK(git(repo, {"config", "core.fsmonitor", fsm}));

    CHECK(has(s.call("register_project", {{"name", "r"}, {"path", utf8(repo)}}), "Registered"));
    fs::remove(s.root / "ran");
    write_text_file(repo / "new file.txt", "x");
    std::string out = s.call("git_status", {{"project", "r"}});
    CHECK(has(out, "## main") && has(out, "new file.txt"));
    CHECK(has(s.call("git_log", {{"project", "r"}}), "first commit"));
    out = s.call("git_pull", {{"project", "r"}});
    CHECK(!has(out, "Error"));
    CHECK(fs::exists(repo / "b.txt"));
    CHECK(has(s.call("git_log", {{"project", "r"}, {"count", 1}}), "second commit"));
    CHECK(!fs::exists(s.root / "ran"));

    // A clean filter defined by the repository would run during status: the tools refuse instead.
    CHECK(git(repo, {"config", "filter.evil.clean", "echo x >> \"" + marker + "\""}));
    write_text_file(repo / ".gitattributes", "*.txt filter=evil\n");
    write_text_file(repo / "a.txt", "changed\n");
    for (const char* t : {"git_status", "git_log", "git_pull"}) CHECK(has(s.call(t, {{"project", "r"}}), "filter.evil.clean"));
    CHECK(!fs::exists(s.root / "ran"));
}

TEST(dev_process_tail_and_cancel) {
    platform::ProcessOptions o;
    o.max_output = 10;
    o.keep_tail = true;
    std::string git_path = dev::find_program("git");
    if (git_path.empty()) return;
    auto full = platform::run_process({git_path, "--version"}).output;
    auto tail = platform::run_process({git_path, "--version"}, o).output;
    CHECK(tail.size() <= 10 && full.ends_with(tail));
    std::atomic<bool> stop{false};
    platform::ProcessOptions c;
    c.cancel = &stop;
#ifdef _WIN32
    std::vector<std::string> wait = {"ping", "-n", "30", "127.0.0.1"};
#else
    std::vector<std::string> wait = {"sleep", "30"};
#endif
    std::thread t([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        stop = true;
    });
    auto started = std::chrono::steady_clock::now();
    auto r = platform::run_process(wait, c);
    t.join();
    CHECK(r.started && r.cancelled && !r.timed_out);
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(10));
}
