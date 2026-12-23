#pragma once
// Unpacking archives with the libarchive built into the app: zip, 7z, rar, tar (plain or compressed), cab,
// iso, lha, cpio, ar, and single compressed files. Nothing is ever overwritten, links are only created on request, and by default
// an archive is checked as a whole before anything is written from it.
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace vc::archive {

struct Limits {
    uint64_t max_entries = 100'000;
    uint64_t max_total_bytes = 16ull << 30;  // after unpacking
    // A bomb unpacks to vastly more than its own size; small results are not worth judging by ratio.
    uint64_t max_ratio = 200;
    uint64_t ratio_floor_bytes = 100ull << 20;
};

struct Options {
    Limits limits;
    std::string password;      // for encrypted zips
    int strip = 0;             // leading folders to drop from every name (entries with no more than that are left out)
    std::wstring only_suffix;  // unpack only files ending in this (e.g. L".dll")
    bool skip_links = false;   // leave links out instead of refusing the archive
    int* links_left_out = nullptr;  // with skip_links: how many extract() left out
    // For our own downloads: create symbolic and hard links whose targets are relative and never go up ("..").
    bool make_links = false;
    bool check_first = true;   // false skips the extra pass, for downloads already verified by checksum
    const std::atomic<bool>* cancel = nullptr;
};

struct Item {
    std::wstring name;
    uint64_t size = 0;  // 0 when the archive does not say
    bool dir = false;
};

// Unpacks into `dest`, a folder that is empty or does not exist yet. Returns "" or why it failed (and then nothing that
// was unpacked is left behind).
std::string extract(const std::filesystem::path& archive, const std::filesystem::path& dest, const Options& options = {});

// The names inside (links are not listed), without unpacking anything. Returns "" or why it failed.
std::string list(const std::filesystem::path& archive, std::vector<Item>& out, const Options& options = {});

// "photos.tar.gz" -> "photos": the folder an archive is unpacked into by default.
std::wstring base_name(const std::filesystem::path& archive);

// Whether an entry name stays inside the folder it is unpacked to: relative, no "..", no control characters. On Windows
// it must also mean what it says: no drive or stream (":"), no device names, no trailing dots or spaces.
bool safe_entry_name(const std::wstring& name);

}  // namespace vc::archive
