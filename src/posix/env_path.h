#pragma once
// A desktop app started from Finder, the Dock or a login entry gets a minimal PATH, unlike Windows where every process
// has the user's. Developer tools, plugin tools and MCP servers need the usual per-user and package manager folders.
#include <string>
#include <vector>

namespace vc::platform {

// `path` with each of `extra` that is not already listed appended (order kept, so the user's own entries win).
std::string augmented_path(const std::string& path, const std::vector<std::string>& extra);
std::vector<std::string> user_bin_dirs(const std::string& home);
// Applies the two to this process's environment. Call once, before any thread starts.
void add_user_bin_dirs();

}  // namespace vc::platform
