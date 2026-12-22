#pragma once
// Logic behind the voice developer tools (tools/dev_tools.cpp): the registered project folders, finding programs, and
// checking that running git in a folder cannot execute anything the folder's own configuration asks for.
#include <filesystem>
#include <string>
#include <vector>

#include "platform/process.h"

namespace vc::dev {

struct Project {
    std::string name;
    std::string path;                      // absolute, UTF-8
    std::vector<std::string> build, test;  // argv; empty = not configured
    int timeout_s = 300;                   // for build/test
};

struct Store {
    std::vector<Project> projects;
    std::vector<std::string> editor;  // argv; the project folder is appended. Empty = VS Code if found.
};

Store load_store();
bool save_store(const Store& s);
void set_storage_path_for_tests(const std::filesystem::path& p);  // empty = <app data>/dev_projects.json

// Case-insensitive; null when there is no such project.
Project* find_project(Store& s, const std::string& name);

// Splits a command line into argv. Double or single quotes group words; there is no shell, so shell operators are refused.
bool split_command(const std::string& line, std::vector<std::string>& argv, std::string& error);

// Looks `name` up in the absolute directories of PATH, never inside `avoid` (a repository must not be able to stand in for
// git or gh). Returns "" when not found.
std::string find_program(const std::string& name, const std::filesystem::path& avoid = {});
bool is_inside(const std::filesystem::path& child, const std::filesystem::path& parent);

struct ConfigEntry {
    std::string scope, key, value;
};
// Parses `git config --list --show-scope -z`.
std::vector<ConfigEntry> parse_config_list(const std::string& out);
// True when a repository-level key cannot make git run a program (or is always overridden by our command line).
bool config_key_is_harmless(const std::string& key);
// Keys set by the repository itself that are not known to be harmless.
std::vector<std::string> risky_config_keys(const std::vector<ConfigEntry>& entries);

// Runs git in `dir` with hooks, fsmonitor, submodule recursion, prompts and unusual transports switched off.
platform::ProcessResult run_git(const std::string& dir, const std::vector<std::string>& args, int timeout_ms = 30000,
                                size_t max_output = 6000);
// Reads the repository's configuration (which runs nothing). `risky` lists what would make other git commands unsafe.
bool inspect_repo(const std::string& dir, std::vector<ConfigEntry>& config, std::vector<std::string>& risky, std::string& error);

// "owner/repo" for a github.com remote URL, else "".
std::string github_slug(const std::string& url);

}  // namespace vc::dev
