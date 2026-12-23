#pragma once
// Logic behind the file management tools (each OS): path resolving, safety checks, no-overwrite move/copy and the
// organise-by-type planner. Kept apart from the tool registration so it can be unit tested.
#include <filesystem>
#include <string>
#include <vector>

namespace vc::tools::fileops {

bool exists_any(const std::filesystem::path& p);  // includes broken links

std::filesystem::path known_folder_path(const std::string& name);  // "documents", "downloads", ... ; empty if unknown

// Accepts a full path, or one starting with a known folder name ("downloads\\a.pdf", "~\\x"). Returns an empty path and
// sets `error` for relative paths, wildcards, device paths and names Windows would silently alter.
std::filesystem::path resolve_path(const std::string& text, std::string& error);

bool is_inside(const std::filesystem::path& child, const std::filesystem::path& parent);  // true if equal or below
bool in_system_area(const std::filesystem::path& p);    // Windows / Program Files: nothing is written or removed there
bool is_protected_item(const std::filesystem::path& p);  // may not be moved, renamed or deleted (drive roots, user folders...)
bool is_executable_type(const std::filesystem::path& p);  // opening it runs code
bool is_risky_destination(const std::filesystem::path& p);  // executable name, or inside a Startup folder

// Never overwrite. Return "" on success, otherwise the reason.
std::string move_item(const std::filesystem::path& from, const std::filesystem::path& to);
std::string copy_item(const std::filesystem::path& from, const std::filesystem::path& to);
// `p` if free, otherwise "name (2).ext", "name (3).ext", ...
std::filesystem::path unique_path(const std::filesystem::path& p);

struct PlannedMove {
    std::filesystem::path from, to;
    std::string category;
};
struct Plan {
    std::vector<PlannedMove> moves;
    size_t left_alone = 0;  // unknown types, shortcuts, partial downloads, hidden files
    std::string error;      // the folder must not be organised
};
std::string category_of(const std::filesystem::path& file);  // "" = leave where it is
Plan plan_organise(const std::filesystem::path& folder);
std::string summarize_plan(const Plan& plan, size_t max_lines);
int apply_plan(const Plan& plan, std::string& first_error);  // returns how many files moved

}  // namespace vc::tools::fileops
