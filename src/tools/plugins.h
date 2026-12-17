#pragma once
// Plugin tools: JSON manifests in <app data>/tools/*.json that describe external commands the assistant may call.
// The manifest format is specified in docs/PLUGIN_TOOLS.md (the source of truth for field names and rules).
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

#include "tools/registry.h"

namespace vc::plugins {

struct LoadReport {
    std::vector<std::string> loaded;                              // tool names registered
    std::vector<std::pair<std::string, std::string>> errors;      // {file name, reason} for manifests that were rejected
};

// Test hook: use `dir` instead of <app data>/tools (empty path restores the default).
void set_tools_dir_for_tests(const std::filesystem::path& dir);

// <app data>/tools (created on demand).
std::filesystem::path tools_dir();

// Checks a manifest against docs/PLUGIN_TOOLS.md (names, schema, run section, limits). On failure `err` says why.
bool validate(const nlohmann::json& manifest, std::string* err);

// Validates and writes <tools_dir>/<name>.json (atomically). Overwrites a plugin of the same name.
bool save_tool(const nlohmann::json& manifest, std::string* err);
bool remove_tool(const std::string& name, std::string* err);

// All valid manifests currently on disk (invalid files are skipped).
std::vector<nlohmann::json> list_manifests();

// (Re)loads every manifest into `reg`: first removes all tools with source "plugin", then registers the valid ones
// (source = "plugin"). Plugin tools never replace a built-in tool of the same name; such manifests are reported as errors.
LoadReport load_into(tools::Registry& reg);

}  // namespace vc::plugins
