// Developer tools: command splitting, git configuration screening, and the tools against scratch repositories.
#include <atomic>
#include <filesystem>
#include <thread>
#include <nlohmann/json.hpp>

#include "platform/process.h"
#include "test.h"
#include "tools/builtin.h"
#include "tools/dev_git.h"
#include "tools/dev_github.h"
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

TEST(dev_github_slug) {
    CHECK(dev::github_slug("https://github.com/o/r.git") == "o/r");
    CHECK(dev::github_slug("git@github.com:o/r.name") == "o/r.name");
    CHECK(dev::github_slug("ssh://git@github.com/o/r") == "o/r");
    CHECK(dev::github_slug("https://evil.example/github.com/o/r").empty());
    CHECK(dev::github_slug("https://github.com.evil.example/o/r").empty());
    CHECK(dev::github_slug("ext::sh -c x").empty());
}

TEST(dev_token_only_goes_to_github) {
    CHECK(dev::token_allowed_for("https://github.com/o/r.git"));
    CHECK(dev::token_allowed_for("https://user@github.com/o/r"));
    for (const char* url : {"http://github.com/o/r", "https://github.com.evil.example/o/r", "https://evil.example/github.com/",
                            "https://github.com@evil.example/o/r", "https://evil.example?@github.com/o",
                            "https://evil.example\\@github.com/o", "git@github.com:o/r", "file:///c/repo"})
        CHECK(!dev::token_allowed_for(url));
    CHECK(dev::redact_urls("failed for https://me:secret@github.com/o/r") == "failed for https://github.com/o/r");
    CHECK(dev::relative_age(5) == "5 seconds ago" && dev::relative_age(3600 * 2) == "2 hours ago");
    CHECK(dev::relative_age(86400 * 3) == "3 days ago" && dev::relative_age(86400 * 400) == "1 year ago");
}

TEST(dev_ci_request_and_answer) {
    HttpRequest q = dev::ci_request("o/r", "feature/a&b", "tok");
    CHECK(q.url == "https://api.github.com/repos/o/r/actions/runs?per_page=6&branch=feature%2Fa%26b");
    auto auth = [](const HttpRequest& r) {
        for (auto& h : r.headers)
            if (h.first == "Authorization") return h.second;
        return std::string();
    };
    CHECK(auth(q) == "Bearer tok");
    CHECK(auth(dev::ci_request("o/r", "", "")).empty());
    CHECK(auth(dev::ci_request("o/r", "", "a\r\nX-Evil: 1")).empty());
    HttpResponse res;
    res.status = 200;
    res.body = R"({"workflow_runs":[{"name":"CI","display_title":"fix","status":"in_progress","conclusion":null,"created_at":"t1"},
                                   {"name":"CI","display_title":"old","status":"completed","conclusion":"failure","created_at":"t0"}]})";
    std::string out = dev::format_ci_runs(res, "o/r", "main", false, "DATA\n");
    CHECK(has(out, "o/r on main") && has(out, "DATA\nin_progress: CI - fix (t1)") && has(out, "failure: CI - old"));
    res.body = R"({"workflow_runs":[]})";
    CHECK(has(dev::format_ci_runs(res, "o/r", "", false, ""), "No CI runs"));
    res.body = "<html>";
    CHECK(has(dev::format_ci_runs(res, "o/r", "", false, ""), "Error"));
    res.status = 404;
    CHECK(has(dev::format_ci_runs(res, "o/r", "", false, ""), "save a GitHub token"));
    res.status = 0;
    res.error = "offline";
    CHECK(has(dev::format_ci_runs(res, "o/r", "", false, ""), "offline"));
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
    CHECK(has(out, "## main...origin/main") && has(out, "?? new file.txt"));
    CHECK(has(s.call("git_log", {{"project", "r"}}), "first commit"));
    out = s.call("git_pull", {{"project", "r"}});
    CHECK(!has(out, "Error"));
    CHECK(fs::exists(repo / "b.txt"));
    CHECK(has(s.call("git_log", {{"project", "r"}, {"count", 1}}), "second commit"));
    CHECK(!fs::exists(s.root / "ran"));

    CHECK(has(s.call("git_pull", {{"project", "r"}}), "Already up to date"));

    // A filter defined by the repository would run during a real git status: nothing here runs it.
    CHECK(git(repo, {"config", "filter.evil.clean", "echo x >> \"" + marker + "\""}));
    CHECK(git(repo, {"config", "filter.evil.smudge", "echo x >> \"" + marker + "\""}));
    write_text_file(repo / ".gitattributes", "*.txt filter=evil\n");
    write_text_file(repo / "a.txt", "changed\n");
    CHECK(has(s.call("git_status", {{"project", "r"}}), " M a.txt"));
    CHECK(has(s.call("git_log", {{"project", "r"}}), "second commit"));

    // Local changes are never overwritten.
    write_text_file(up / "a.txt", "upstream\n");
    CHECK(git(up, {"commit", "-qam", "third commit"}));
    std::string text;
    out = s.call("git_pull", {{"project", "r"}});  // the filter is needed for a.txt
    CHECK(has(out, "Error") && has(out, "filter"));
    fs::remove(repo / ".gitattributes");
    out = s.call("git_pull", {{"project", "r"}});
    CHECK(has(out, "local changes") && has(out, "a.txt"));
    CHECK(read_text_file(repo / "a.txt", text) && text == "changed\n");
    CHECK(has(s.call("git_log", {{"project", "r"}, {"count", 1}}), "second commit"));

    // Both sides have new commits.
    write_text_file(repo / "a.txt", "one\n");
    write_text_file(repo / "c.txt", "mine\n");
    CHECK(git(repo, {"-c", "core.fsmonitor=false", "add", "c.txt"}) && git(repo, {"-c", "core.fsmonitor=false", "commit", "-qm", "local"}));
    fs::remove(s.root / "ran");  // the real git used to set this up ran the hooks
    CHECK(has(s.call("git_pull", {{"project", "r"}}), "fast-forward"));
    CHECK(has(s.call("git_status", {{"project", "r"}}), "ahead 1, behind 1"));

    // A working folder moved elsewhere by the repository's settings is refused.
    CHECK(git(repo, {"config", "core.worktree", utf8(s.root / "upstream")}));
    for (const char* t : {"git_status", "git_log", "git_pull"}) CHECK(has(s.call(t, {{"project", "r"}}), "another folder"));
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
