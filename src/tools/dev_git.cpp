#include "tools/dev_git.h"

#include <git2.h>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <memory>
#include <mutex>
#include <regex>
#include <vector>

#include "tools/dev_projects.h"
#include "util.h"

namespace vc::dev {
namespace {
namespace fs = std::filesystem;

template <class T, void (*F)(T*)>
struct Freer {
    void operator()(T* p) const { F(p); }
};
template <class T, void (*F)(T*)>
using Ptr = std::unique_ptr<T, Freer<T, F>>;
using RepoPtr = Ptr<git_repository, git_repository_free>;
using RefPtr = Ptr<git_reference, git_reference_free>;
using RemotePtr = Ptr<git_remote, git_remote_free>;
using ConfigPtr = Ptr<git_config, git_config_free>;
using CommitPtr = Ptr<git_commit, git_commit_free>;
using TreePtr = Ptr<git_tree, git_tree_free>;
using DiffPtr = Ptr<git_diff, git_diff_free>;
using StatusPtr = Ptr<git_status_list, git_status_list_free>;
using WalkPtr = Ptr<git_revwalk, git_revwalk_free>;

struct Buf {
    git_buf b = GIT_BUF_INIT;
    ~Buf() { git_buf_dispose(&b); }
    std::string str() const { return b.ptr ? std::string(b.ptr, b.size) : std::string(); }
};

void init_library() {
    static std::once_flag once;
    std::call_once(once, [] {
        git_libgit2_init();
        git_libgit2_opts(GIT_OPT_SET_SERVER_CONNECT_TIMEOUT, 30000);
        git_libgit2_opts(GIT_OPT_SET_SERVER_TIMEOUT, 60000);  // per read or write
        git_libgit2_opts(GIT_OPT_SET_USER_AGENT, "VoiceController");
    });
}

std::string last_error() {
    const git_error* e = git_error_last();
    return redact_urls(e && e->message ? e->message : "unknown error");
}
GitResult fail(const std::string& what) { return {false, what}; }
GitResult failed(const std::string& doing) { return {false, doing + ": " + last_error()}; }

fs::path path_of(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

// Opens the repository holding `dir`, and refuses one whose working folder is somewhere else (core.worktree).
bool open_repo(const std::string& dir, RepoPtr& repo, std::string& error) {
    init_library();
    git_repository* r = nullptr;
    int rc = git_repository_open_ext(&r, dir.c_str(), 0, nullptr);
    if (rc) {
        error = rc == GIT_ENOTFOUND ? "That folder is not a git repository." : "Could not open the repository: " + last_error();
        return false;
    }
    repo.reset(r);
    const char* work = git_repository_workdir(r);
    if (git_repository_is_bare(r) || !work) {
        error = "That folder is a bare git repository, with no working files.";
        return false;
    }
    if (!is_inside(path_of(dir), path_of(work))) {
        error = std::string("This repository's settings point its working files at another folder (") + work +
                "), so nothing was done.";
        return false;
    }
    return true;
}

ConfigPtr config_snapshot(git_repository* repo) {
    git_config* c = nullptr;
    git_repository_config_snapshot(&c, repo);
    return ConfigPtr(c);
}
std::string config_value(git_config* c, const std::string& key) {
    const char* v = nullptr;
    return c && !git_config_get_string(&v, c, key.c_str()) && v ? v : "";
}
bool config_on(git_config* c, const char* key) {
    int v = 0;
    return c && !git_config_get_bool(&v, c, key) && v;
}

// "" when HEAD is detached; the branch name (also for a branch with no commits yet) otherwise.
std::string current_branch(git_repository* repo) {
    git_reference* h = nullptr;
    if (git_reference_lookup(&h, repo, "HEAD")) return {};
    RefPtr head(h);
    const char* target = git_reference_symbolic_target(h);
    std::string t = target ? target : "";
    return t.starts_with("refs/heads/") ? t.substr(11) : std::string();
}

std::string short_id(const git_oid* id) {
    char s[8];
    git_oid_tostr(s, sizeof(s), id);
    return s;
}

std::string branch_line(git_repository* repo) {
    std::string branch = current_branch(repo);
    if (branch.empty()) return "## HEAD (detached)";
    std::string out = "## " + branch;
    git_reference* h = nullptr;
    if (git_repository_head(&h, repo)) return "## No commits yet on " + branch;
    RefPtr head(h);
    git_reference* u = nullptr;
    if (git_branch_upstream(&u, h)) return out;
    RefPtr upstream(u);
    out += std::string("...") + git_reference_shorthand(u);
    size_t ahead = 0, behind = 0;
    const git_oid *a = git_reference_target(h), *b = git_reference_target(u);
    if (a && b && !git_graph_ahead_behind(&ahead, &behind, repo, a, b) && (ahead || behind)) {
        out += " [";
        if (ahead) out += "ahead " + std::to_string(ahead) + (behind ? ", " : "");
        if (behind) out += "behind " + std::to_string(behind);
        out += "]";
    }
    return out;
}

std::string status_line(const git_status_entry& e) {
    const unsigned s = e.status;
    char x = ' ', y = ' ';
    if (s & GIT_STATUS_CONFLICTED) x = y = 'U';
    else {
        if (s & GIT_STATUS_INDEX_NEW) x = 'A';
        if (s & GIT_STATUS_INDEX_MODIFIED) x = 'M';
        if (s & GIT_STATUS_INDEX_DELETED) x = 'D';
        if (s & GIT_STATUS_INDEX_RENAMED) x = 'R';
        if (s & GIT_STATUS_INDEX_TYPECHANGE) x = 'T';
        if (s & GIT_STATUS_WT_MODIFIED) y = 'M';
        if (s & GIT_STATUS_WT_DELETED) y = 'D';
        if (s & GIT_STATUS_WT_RENAMED) y = 'R';
        if (s & GIT_STATUS_WT_TYPECHANGE) y = 'T';
        if (s & GIT_STATUS_WT_NEW) x = y = '?';
    }
    const git_diff_delta* d = e.index_to_workdir ? e.index_to_workdir : e.head_to_index;
    std::string path = d && d->new_file.path ? d->new_file.path : "";
    if (e.head_to_index && (s & GIT_STATUS_INDEX_RENAMED))
        path = std::string(e.head_to_index->old_file.path) + " -> " + e.head_to_index->new_file.path;
    return std::string{x, y, ' '} + path;
}

// ---- fetch ----------------------------------------------------------------------------------------------------

struct FetchState {
    const std::string* token;
    const std::atomic<bool>* cancel;
    std::chrono::steady_clock::time_point deadline;
    bool token_sent = false;
    bool wanted_login = false;
    bool stop() const { return (cancel && cancel->load()) || std::chrono::steady_clock::now() > deadline; }
};

int on_credentials(git_credential** out, const char* url, const char*, unsigned allowed, void* payload) {
    auto* s = static_cast<FetchState*>(payload);
    s->wanted_login = true;
    // Once: a rejected token must not be retried for ever.
    if (s->token_sent || s->token->empty() || !(allowed & GIT_CREDENTIAL_USERPASS_PLAINTEXT) || !url || !token_allowed_for(url))
        return GIT_EAUTH;
    s->token_sent = true;
    return git_credential_userpass_plaintext_new(out, "x-access-token", s->token->c_str());
}

// A repository setting (http.sslVerify=false) must not turn certificate checking off.
int on_certificate(git_cert*, int valid, const char*, void*) { return valid ? 0 : GIT_ECERTIFICATE; }

int on_progress(const git_indexer_progress*, void* payload) { return static_cast<FetchState*>(payload)->stop() ? GIT_EUSER : 0; }
int on_sideband(const char*, int, void* payload) { return static_cast<FetchState*>(payload)->stop() ? GIT_EUSER : 0; }

// Empty on success.
std::string fetch(git_repository* repo, const std::string& remote_name, const std::string& token, const std::atomic<bool>* cancel) {
    git_remote* r = nullptr;
    if (git_remote_lookup(&r, repo, remote_name.c_str())) return "Could not read the remote '" + remote_name + "': " + last_error();
    RemotePtr remote(r);
    std::string url = git_remote_url(r) ? git_remote_url(r) : "";
    if (url.starts_with("git@") || url.starts_with("ssh://")) {
        // No SSH in the built-in library. A GitHub repository can be fetched over HTTPS instead.
        std::string slug = github_slug(url);
        if (slug.empty())
            return "This project's remote uses SSH, which the built-in git does not support. Use an https remote, or pull in a "
                   "terminal.";
        url = "https://github.com/" + slug + ".git";
        if (git_remote_set_instance_url(r, url.c_str())) return "Could not use " + url + ": " + last_error();
    }
    FetchState state{&token, cancel, std::chrono::steady_clock::now() + std::chrono::minutes(5)};
    git_fetch_options o = GIT_FETCH_OPTIONS_INIT;
    o.callbacks.credentials = on_credentials;
    o.callbacks.certificate_check = on_certificate;
    o.callbacks.transfer_progress = on_progress;
    o.callbacks.sideband_progress = on_sideband;
    o.callbacks.payload = &state;
    o.proxy_opts.type = GIT_PROXY_AUTO;
    o.follow_redirects = GIT_REMOTE_REDIRECT_NONE;
    if (!git_remote_fetch(r, nullptr, &o, "pull")) return {};
    if (state.stop()) return cancel && cancel->load() ? "Stopped." : "The download took too long and was stopped.";
    std::string why = last_error();
    if (state.wanted_login || why.find("401") != std::string::npos || why.find("404") != std::string::npos) {
        if (!token_allowed_for(url))
            return "The remote asks for a login. Only GitHub private repositories are supported (with a token saved in "
                   "Settings); pull this one in a terminal. (" + why + ")";
        return token.empty() ? "GitHub would not give access. For a private repository, save a GitHub token in Settings. (" + why + ")"
                             : "GitHub refused the saved token for this repository; check its permissions and expiry. (" + why + ")";
    }
    return "Could not fetch: " + why;
}

// The name of a content filter the update would need for one of its files, or "". Filters are programs; the app runs
// none, so checking such a file out would write the wrong content.
std::string filter_needed(git_repository* repo, git_config* cfg, const git_commit* from, const git_commit* to) {
    git_tree *a = nullptr, *b = nullptr;
    if (git_commit_tree(&a, from) || git_commit_tree(&b, to)) {
        git_tree_free(a);
        return {};
    }
    TreePtr ta(a), tb(b);
    git_diff* d = nullptr;
    if (git_diff_tree_to_tree(&d, repo, a, b, nullptr)) return {};
    DiffPtr diff(d);
    git_attr_options o = GIT_ATTR_OPTIONS_INIT;
    o.flags = GIT_ATTR_CHECK_FILE_THEN_INDEX | GIT_ATTR_CHECK_INCLUDE_COMMIT;
    git_oid_cpy(&o.attr_commit_id, git_commit_id(to));
    for (size_t i = 0, n = git_diff_num_deltas(d); i < n; ++i) {
        const git_diff_delta* delta = git_diff_get_delta(d, i);
        if (delta->status == GIT_DELTA_DELETED) continue;
        const char* value = nullptr;
        if (git_attr_get_ext(&value, repo, &o, delta->new_file.path, "filter") || git_attr_value(value) != GIT_ATTR_VALUE_STRING)
            continue;
        const std::string name = value, key = "filter." + name;
        if (name == "lfs" || !config_value(cfg, key + ".smudge").empty() || !config_value(cfg, key + ".process").empty()) return name;
    }
    return {};
}

int on_conflict(git_checkout_notify_t, const char* path, const git_diff_file*, const git_diff_file*, const git_diff_file*,
                void* payload) {
    auto* names = static_cast<std::vector<std::string>*>(payload);
    if (path && names->size() < 8) names->push_back(path);
    return 0;
}
}  // namespace

std::string redact_urls(const std::string& text) {
    static const std::regex re("(://)[^/@\\s'\"]+@");
    return std::regex_replace(text, re, "$1");
}

std::string github_slug(const std::string& url) {
    static const std::regex re(
        "^(?:https://(?:[^/@]*@)?github\\.com/|git@github\\.com:|ssh://git@github\\.com(?::[0-9]+)?/)"
        "([A-Za-z0-9][A-Za-z0-9_-]*/[A-Za-z0-9._-]+?)(?:\\.git)?/?$");
    std::smatch m;
    return std::regex_match(url, m, re) ? m[1].str() : std::string();
}

bool token_allowed_for(const std::string& url) {
    static const std::regex re("^https://(?:[^/@?#\\\\]*@)?github\\.com(?::443)?(?:/.*)?$");
    return std::regex_match(url, re);
}

std::string relative_age(long long s) {
    if (s < 0) return "in the future";
    auto say = [](long long n, const char* unit) { return std::to_string(n) + " " + unit + (n == 1 ? " ago" : "s ago"); };
    if (s < 90) return say(s, "second");
    if (s < 90 * 60) return say((s + 30) / 60, "minute");
    if (s < 36 * 3600) return say((s + 1800) / 3600, "hour");
    const long long days = (s + 43200) / 86400;
    if (days < 14) return say(days, "day");
    if (days < 70) return say((days + 3) / 7, "week");
    if (days < 365) return say((days + 15) / 30, "month");
    return say((days + 182) / 365, "year");
}

GitResult git_status(const std::string& dir) {
    RepoPtr repo;
    std::string error;
    if (!open_repo(dir, repo, error)) return fail(error);
    git_status_options o = GIT_STATUS_OPTIONS_INIT;
    // No UPDATE_INDEX: asking for status changes nothing.
    o.flags = GIT_STATUS_OPT_INCLUDE_UNTRACKED | GIT_STATUS_OPT_RENAMES_HEAD_TO_INDEX | GIT_STATUS_OPT_EXCLUDE_SUBMODULES;
    git_status_list* l = nullptr;
    if (git_status_list_new(&l, repo.get(), &o)) return failed("Could not read the status");
    StatusPtr list(l);
    std::string out = branch_line(repo.get());
    const size_t n = git_status_list_entrycount(l);
    for (size_t i = 0; i < n; ++i) {
        if (out.size() > 5500) {
            out += "\n... and " + std::to_string(n - i) + " more changed files";
            break;
        }
        out += "\n" + status_line(*git_status_byindex(l, i));
    }
    return {true, out};
}

GitResult git_log(const std::string& dir, int count) {
    RepoPtr repo;
    std::string error;
    if (!open_repo(dir, repo, error)) return fail(error);
    git_revwalk* w = nullptr;
    if (git_revwalk_new(&w, repo.get())) return failed("Could not read the history");
    WalkPtr walk(w);
    git_revwalk_sorting(w, GIT_SORT_TIME);
    if (git_revwalk_push_head(w)) return fail("There are no commits yet.");
    std::string out;
    git_oid id;
    const long long now = static_cast<long long>(std::time(nullptr));
    for (int i = 0; i < count && !git_revwalk_next(&id, w); ++i) {
        git_commit* c = nullptr;
        if (git_commit_lookup(&c, repo.get(), &id)) break;  // the end of a shallow clone
        CommitPtr commit(c);
        const git_signature* a = git_commit_author(c);
        const char* summary = git_commit_summary(c);
        out += (i ? "\n" : "") + short_id(&id) + " " + relative_age(now - a->when.time) + ", " + a->name + ": " +
               (summary ? summary : "");
    }
    return {true, out};
}

GitResult git_pull(const std::string& dir, const std::string& github_token, const std::atomic<bool>* cancel) {
    RepoPtr repo;
    std::string error;
    if (!open_repo(dir, repo, error)) return fail(error);
    git_repository* r = repo.get();
    if (git_repository_state(r) != GIT_REPOSITORY_STATE_NONE)
        return fail("A merge, rebase or similar is in progress in this repository; finish it first.");
    ConfigPtr cfg = config_snapshot(r);
    if (config_on(cfg.get(), "core.sparsecheckout")) return fail("This is a sparse checkout; pull it in a terminal.");

    git_reference* h = nullptr;
    if (git_repository_head(&h, r)) return fail("There are no commits yet.");
    RefPtr head(h);
    if (!git_reference_is_branch(h)) return fail("HEAD is not on a branch, so there is nothing to pull into.");
    const std::string branch = git_reference_shorthand(h);
    Buf remote_name;
    if (git_branch_upstream_remote(&remote_name.b, r, git_reference_name(h)))
        return fail("The branch " + branch + " does not follow a remote branch.");
    if (remote_name.str() != ".") {
        if (std::string e = fetch(r, remote_name.str(), github_token, cancel); !e.empty()) return fail(e);
    }

    git_reference* u = nullptr;
    if (git_branch_upstream(&u, h)) return failed("The branch this one follows is gone");
    RefPtr upstream(u);
    git_reference* resolved = nullptr;
    if (git_reference_resolve(&resolved, u)) return failed("Could not read the remote branch");
    RefPtr target_ref(resolved);
    const git_oid *ours = git_reference_target(h), *theirs = git_reference_target(resolved);
    if (git_oid_equal(ours, theirs) || git_graph_descendant_of(r, ours, theirs) == 1) return {true, "Already up to date."};
    if (git_graph_descendant_of(r, theirs, ours) != 1)
        return fail("Not possible to fast-forward: " + branch + " and " + git_reference_shorthand(u) +
                    " have both changed. Merge or rebase in a terminal.");

    git_commit *a = nullptr, *b = nullptr;
    if (git_commit_lookup(&a, r, ours)) return failed("Could not read the current commit");
    CommitPtr from(a);
    if (git_commit_lookup(&b, r, theirs)) return failed("Could not read the new commit");
    CommitPtr to(b);
    if (std::string f = filter_needed(r, cfg.get(), a, b); !f.empty())
        return fail("The new commits contain files that need the '" + f +
                    "' git filter (a separate program, such as Git LFS), which the app does not run. Pull in a terminal.");

    std::vector<std::string> conflicts;
    git_checkout_options co = GIT_CHECKOUT_OPTIONS_INIT;
    co.checkout_strategy = GIT_CHECKOUT_SAFE | GIT_CHECKOUT_DONT_OVERWRITE_IGNORED;  // never discards local work
    co.notify_flags = GIT_CHECKOUT_NOTIFY_CONFLICT;
    co.notify_cb = on_conflict;
    co.notify_payload = &conflicts;
    if (git_checkout_tree(r, reinterpret_cast<const git_object*>(b), &co)) {
        if (conflicts.empty()) return failed("Could not update the files");
        std::string names;
        for (auto& c : conflicts) names += "\n" + c;
        return fail("Nothing was changed: these files have local changes that the update would overwrite:" + names);
    }
    git_reference* moved = nullptr;
    if (git_reference_set_target(&moved, h, theirs, "pull: Fast-forward")) return failed("Could not move the branch");
    git_reference_free(moved);
    size_t ahead = 0, behind = 0;
    git_graph_ahead_behind(&ahead, &behind, r, ours, theirs);
    return {true, "Fast-forwarded " + branch + " from " + short_id(ours) + " to " + short_id(theirs) + " (" +
                      std::to_string(behind) + (behind == 1 ? " new commit)." : " new commits).")};
}

bool git_repo_info(const std::string& dir, RepoInfo& out, std::string& error) {
    RepoPtr repo;
    if (!open_repo(dir, repo, error)) return false;
    out.branch = current_branch(repo.get());
    ConfigPtr cfg = config_snapshot(repo.get());
    std::string name = out.branch.empty() ? "" : config_value(cfg.get(), "branch." + out.branch + ".remote");
    if (name.empty() || name == ".") name = "origin";
    git_remote* r = nullptr;
    if (!git_remote_lookup(&r, repo.get(), name.c_str())) {
        RemotePtr remote(r);
        if (git_remote_url(r)) out.github_slug = github_slug(git_remote_url(r));
    }
    return true;
}

}  // namespace vc::dev
