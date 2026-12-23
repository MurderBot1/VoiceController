#pragma once
// Creating zip files with the miniz built into the app (Windows). Nothing is ever overwritten and links are never
// followed. Unpacking, of zips and everything else, is in tools/archive.h.
#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

namespace vc::zip {

// Creates `dest`, which must not exist, from the files and folders in `sources`. Returns "" or why it failed (and then
// `dest` is not left behind).
std::string create(const std::vector<std::filesystem::path>& sources, const std::filesystem::path& dest,
                   const std::atomic<bool>* cancel = nullptr);

}  // namespace vc::zip
