#pragma once
// git status / log / pull for the developer tools, done by the libgit2 built into the app: no git program is needed, and
// libgit2 runs no hooks, external filters, merge drivers, credential helpers or ssh programs, whatever a repository asks.
#include <atomic>
#include <string>

namespace vc::dev {

struct GitResult {
    bool ok = false;
    std::string text;  // the answer, or why it failed
};

// `dir` is the registered project folder (the repository may be there or above it).
GitResult git_status(const std::string& dir);
GitResult git_log(const std::string& dir, int count);
// Fast-forward only. `github_token` (may be empty) is sent only to https://github.com.
GitResult git_pull(const std::string& dir, const std::string& github_token, const std::atomic<bool>* cancel);

struct RepoInfo {
    std::string branch;       // empty when HEAD is detached
    std::string github_slug;  // "owner/repo" of the branch's remote (else origin), when that is on github.com
};
bool git_repo_info(const std::string& dir, RepoInfo& out, std::string& error);

// "owner/repo" for a github.com remote URL, else "".
std::string github_slug(const std::string& url);
// Whether the saved token may be sent to this URL: https://github.com only.
bool token_allowed_for(const std::string& url);
// "3 days ago", from a number of seconds.
std::string relative_age(long long seconds);
// Removes "user:password@" from any URL in a message.
std::string redact_urls(const std::string& text);

}  // namespace vc::dev
