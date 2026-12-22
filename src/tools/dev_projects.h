#pragma once
// Logic behind the voice developer tools (tools/dev_tools.cpp): the registered project folders, finding programs, and
// running build and test commands. git itself is built in (tools/dev_git.h).
#include <filesystem>
#include <string>
#include <vector>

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
// the editor or a build tool). Returns "" when not found.
std::string find_program(const std::string& name, const std::filesystem::path& avoid = {});
bool is_inside(const std::filesystem::path& child, const std::filesystem::path& parent);

}  // namespace vc::dev
