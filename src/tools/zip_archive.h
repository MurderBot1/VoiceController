#pragma once
// Zip files with the miniz built into the app (Windows). Nothing is ever overwritten, links are never followed, and an
// archive is checked as a whole before anything is written from it.
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace vc::zip {

struct Limits {
    uint64_t max_entries = 100'000;
    uint64_t max_total_bytes = 16ull << 30;  // after unpacking
    // A zip bomb unpacks to vastly more than its own size; small results are not worth judging by ratio.
    uint64_t max_ratio = 200;
    uint64_t ratio_floor_bytes = 100ull << 20;
};

// Creates `dest`, which must not exist, from the files and folders in `sources`. Returns "" or why it failed (and then
// `dest` is not left behind).
std::string create(const std::vector<std::filesystem::path>& sources, const std::filesystem::path& dest,
                   const std::atomic<bool>* cancel = nullptr);

// Unpacks into `dest`, a folder that is empty or does not exist yet. Returns "" or why it failed (and then nothing that
// was unpacked is left behind).
std::string extract(const std::filesystem::path& archive, const std::filesystem::path& dest, const Limits& limits = {},
                    const std::atomic<bool>* cancel = nullptr);

// Whether an entry name stays inside the folder it is unpacked to and means on Windows what it says: relative, no "..",
// no drive or stream (":"), no device names, no trailing dots or spaces.
bool safe_entry_name(const std::wstring& name);

}  // namespace vc::zip
