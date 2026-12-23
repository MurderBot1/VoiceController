#include "tools/archive.h"

#include <windows.h>

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <memory>
#include <set>

#include "util.h"

namespace vc::archive {
namespace {
namespace fs = std::filesystem;

bool stopped(const std::atomic<bool>* cancel) { return cancel && cancel->load(); }

std::wstring lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return (wchar_t)std::towlower(c); });
    return s;
}

// Endings of a file holding one compressed stream.
bool is_compressor_suffix(const std::wstring& ext) {
    for (const wchar_t* s : {L".gz", L".bz2", L".xz", L".zst", L".lz4", L".lzma", L".lz", L".z"})
        if (ext == s) return true;
    return false;
}

struct Closer {
    void operator()(struct ::archive* a) const { archive_read_free(a); }
};
using Reader = std::unique_ptr<struct ::archive, Closer>;

std::string why(struct ::archive* a) {
    const char* s = archive_error_string(a);
    return s ? s : "unknown error";
}

// Only what is compiled into the app is switched on; "all" would include filters that run external programs.
std::string open(const fs::path& path, const Options& options, Reader& out) {
    Reader r(archive_read_new());
    struct ::archive* a = r.get();
    if (!a) return "out of memory";
    for (auto* filter : {archive_read_support_filter_gzip, archive_read_support_filter_bzip2, archive_read_support_filter_xz,
                         archive_read_support_filter_lzma, archive_read_support_filter_lzip, archive_read_support_filter_zstd,
                         archive_read_support_filter_lz4, archive_read_support_filter_compress})
        if (filter(a) != ARCHIVE_OK) return "a decompressor is missing: " + why(a);
    for (auto* format : {archive_read_support_format_zip, archive_read_support_format_7zip, archive_read_support_format_rar,
                         archive_read_support_format_rar5, archive_read_support_format_tar, archive_read_support_format_gnutar,
                         archive_read_support_format_cab, archive_read_support_format_iso9660, archive_read_support_format_lha,
                         archive_read_support_format_cpio, archive_read_support_format_ar})
        format(a);
    // "raw" accepts any bytes, so it is only for names that say they are one compressed file (not a compressed tar).
    const std::wstring ext = lower(path.extension().wstring());
    if (is_compressor_suffix(ext) && lower(path.stem().extension().wstring()) != L".tar") archive_read_support_format_raw(a);
    archive_read_set_option(a, "zip", "hdrcharset", "CP437");  // names not marked as UTF-8 are in the old DOS code page
    archive_read_set_option(a, "tar", "hdrcharset", "UTF-8");
    if (!options.password.empty()) archive_read_add_passphrase(a, options.password.c_str());
    if (archive_read_open_filename_w(a, path.c_str(), 1 << 16) != ARCHIVE_OK) return "not an archive this app can read, or a damaged one";
    out = std::move(r);
    return {};
}

enum class Kind { File, Dir, Skip };

struct Entry {
    std::wstring name;
    Kind kind = Kind::Skip;
    uint64_t size = 0;
    bool sized = false;
    time_t time = 0;
    bool has_time = false;
    bool encrypted = false;
    bool link = false;  // left out
};

// Moves to the next entry and judges it. Returns false at the end or on failure (then `error` says why).
bool next(struct ::archive* a, const fs::path& path, const Options& options, Entry& e, std::string& error) {
    if (stopped(options.cancel)) {
        error = "stopped";
        return false;
    }
    struct ::archive_entry* h = nullptr;
    const int rc = archive_read_next_header(a, &h);
    if (rc == ARCHIVE_EOF) return false;
    if (rc < ARCHIVE_WARN) {
        error = "the archive is damaged, not supported, or protected (" + why(a) + ")";
        return false;
    }
    e = {};
    const bool raw = archive_format(a) == ARCHIVE_FORMAT_RAW;
    if (raw && archive_filter_code(a, 0) == ARCHIVE_FILTER_NONE) {
        error = "not an archive this app can read, or a damaged one";
        return false;
    }

    std::wstring name;
    if (raw) {
        name = path.stem().wstring();  // the one file in "notes.txt.gz" is "notes.txt"
    } else if (const wchar_t* w = archive_entry_pathname_w(h)) {
        name = w;
    } else {
        error = "a file name in it cannot be read";
        return false;
    }
    std::replace(name.begin(), name.end(), L'\\', L'/');
    while (name.starts_with(L"./")) name.erase(0, 2);
    while (!name.empty() && name.back() == L'/') name.pop_back();
    if (name.empty() || name == L".") return true;  // the top folder itself, as tar writes it
    if (!safe_entry_name(name)) {
        error = "it holds a file name that is not safe to unpack: " + narrow(name);
        return false;
    }

    const auto type = archive_entry_filetype(h);
    const bool link = type == AE_IFLNK || archive_entry_hardlink_w(h) != nullptr;
    if (link) {
        if (options.skip_links) {
            e.link = true;
            return true;
        }
        error = "it holds a link, which is not unpacked: " + narrow(name);
        return false;
    }
    if (!raw && type != AE_IFREG && type != AE_IFDIR) {
        error = "it holds something that is not a file or folder: " + narrow(name);
        return false;
    }
    for (int i = 0; i < options.strip; ++i) {
        const size_t slash = name.find(L'/');
        if (slash == std::wstring::npos) return true;
        name.erase(0, slash + 1);
    }
    e.kind = !raw && type == AE_IFDIR ? Kind::Dir : Kind::File;
    if (!options.only_suffix.empty() && (e.kind == Kind::Dir || !lower(name).ends_with(lower(options.only_suffix)))) e.kind = Kind::Skip;
    e.name = std::move(name);
    e.sized = archive_entry_size_is_set(h) != 0;
    e.size = e.sized ? (uint64_t)(std::max)(archive_entry_size(h), la_int64_t(0)) : 0;
    e.has_time = archive_entry_mtime_is_set(h) != 0;
    e.time = archive_entry_mtime(h);
    e.encrypted = archive_entry_is_encrypted(h) != 0;
    return true;
}

std::string locked(struct ::archive* a, const Options& options) {
    const int format = archive_format(a) & ARCHIVE_FORMAT_BASE_MASK;
    if (format != ARCHIVE_FORMAT_ZIP) return "it is password protected, and this app can only open protected zip files";
    return options.password.empty() ? "it is password protected; say the password to open it" : std::string();
}

std::string too_big(uint64_t total, uint64_t archive_size, const Limits& limits) {
    if (total > limits.max_total_bytes) return "it unpacks to more than is allowed";
    if (total > limits.ratio_floor_bytes && total / (std::max)(archive_size, uint64_t(1)) >= limits.max_ratio)
        return "it unpacks to vastly more than its size (a possible archive bomb)";
    return {};
}

// Reads every header and refuses the archive if anything in it is unsafe, before anything is written.
std::string check(const fs::path& path, uint64_t archive_size, const Options& options, uint64_t& total) {
    Reader r;
    if (auto e = open(path, options, r); !e.empty()) return e;
    std::set<std::wstring> files;
    uint64_t count = 0;
    Entry e;
    std::string error;
    while (next(r.get(), path, options, e, error)) {
        if (++count > options.limits.max_entries) return "the archive holds too many files";
        if (e.kind != Kind::File) continue;
        if (e.encrypted)
            if (auto why_locked = locked(r.get(), options); !why_locked.empty()) return why_locked;
        if (e.size > options.limits.max_total_bytes - total) return "it unpacks to more than is allowed";
        total += e.size;
        if (!files.insert(lower(e.name)).second) return "it holds the same file name twice: " + narrow(e.name);
    }
    return error.empty() ? too_big(total, archive_size, options.limits) : error;
}

// Creates the folders above `p` (inside `root`), remembering the new ones.
bool make_folders(const fs::path& root, const fs::path& rel, std::vector<fs::path>& made) {
    fs::path at = root;
    for (const auto& part : rel) {
        if (part.empty()) continue;
        at /= part;
        std::error_code ec;
        if (fs::create_directory(at, ec)) made.push_back(at);
        else if (ec || !fs::is_directory(at, ec)) return false;
    }
    return true;
}

// Copies the current entry into `h`. The limits are applied to what actually comes out, whatever the headers claimed.
std::string copy_data(struct ::archive* a, HANDLE h, uint64_t& total, uint64_t archive_size, const Options& options, const Entry& e) {
    std::vector<char> buffer(1 << 16);
    uint64_t written_here = 0;
    for (;;) {
        if (stopped(options.cancel)) return "stopped";
        const la_ssize_t n = archive_read_data(a, buffer.data(), buffer.size());
        if (n == 0) break;
        if (n < 0) return "could not unpack " + narrow(e.name) + (e.encrypted ? " (wrong password?)" : " (damaged?)") + ": " + why(a);
        written_here += n;
        total += n;
        if (e.sized && written_here > e.size) return "could not unpack " + narrow(e.name) + " (it is bigger than it says)";
        if (auto big = too_big(total, archive_size, options.limits); !big.empty()) return big;
        DWORD written = 0;
        if (!WriteFile(h, buffer.data(), (DWORD)n, &written, nullptr) || written != (DWORD)n) return "could not write " + narrow(e.name) + " (disk full?)";
    }
    if (e.sized && written_here != e.size) return "could not unpack " + narrow(e.name) + " (the archive is cut short)";
    return {};
}
}  // namespace

bool safe_entry_name(const std::wstring& name) {
    if (name.empty() || name.front() == L'/' || name.size() > 1000) return false;
    static const wchar_t* devices[] = {L"con", L"prn", L"aux", L"nul", L"conin$", L"conout$"};
    size_t start = 0;
    while (start < name.size()) {
        size_t end = name.find(L'/', start);
        if (end == std::wstring::npos) end = name.size();
        const std::wstring part = name.substr(start, end - start);
        start = end + 1;
        if (part.empty() || part == L"." || part.back() == L'.' || part.back() == L' ') return false;  // "." also covers ".."
        for (wchar_t c : part)
            if (c < 32 || std::wcschr(L":*?\"<>|\\", c)) return false;
        std::wstring stem = lower(part.substr(0, part.find(L'.')));
        while (!stem.empty() && stem.back() == L' ') stem.pop_back();
        for (const wchar_t* d : devices)
            if (stem == d) return false;
        if (stem.size() == 4 && (stem.starts_with(L"com") || stem.starts_with(L"lpt")) && std::wcschr(L"123456789\u00b9\u00b2\u00b3", stem[3]))
            return false;
    }
    return true;
}

std::wstring base_name(const fs::path& path) {
    fs::path stem = path.stem();
    if (lower(stem.extension().wstring()) == L".tar") stem = stem.stem();
    return stem.wstring();
}

std::string list(const fs::path& path, std::vector<Item>& out, const Options& requested) {
    Options options = requested;
    options.skip_links = true;  // nothing is created, so a link is no reason to refuse
    Reader r;
    if (auto e = open(path, options, r); !e.empty()) return e;
    Entry e;
    std::string error;
    uint64_t count = 0;
    while (next(r.get(), path, options, e, error)) {
        if (++count > options.limits.max_entries) return "the archive holds too many files";
        if (e.kind != Kind::Skip) out.push_back({e.name, e.size, e.kind == Kind::Dir});
    }
    return error;
}

std::string extract(const fs::path& path, const fs::path& dest, const Options& options) {
    std::error_code ec;
    const uint64_t archive_size = fs::file_size(path, ec);
    if (ec) return "could not read the archive";
    uint64_t declared = 0;
    if (options.check_first)
        if (auto e = check(path, archive_size, options, declared); !e.empty()) return e;

    Reader r;
    if (auto e = open(path, options, r); !e.empty()) return e;

    std::vector<fs::path> folders, files;  // what this call created, so a failure can take exactly that away
    const bool existed = fs::exists(dest, ec);
    if (existed && !(fs::is_directory(dest, ec) && fs::is_empty(dest, ec))) return "the destination is not an empty folder";
    if (!existed) {
        if (!fs::create_directories(dest, ec) || ec) return "cannot create " + narrow(dest.wstring());
        folders.push_back(dest);
    }
    const fs::space_info space = fs::space(dest, ec);

    std::string error;
    if (!ec && space.available != static_cast<uintmax_t>(-1) && declared > space.available) error = "there is not enough free space";
    uint64_t total = 0, count = 0;
    Entry e;
    while (error.empty() && next(r.get(), path, options, e, error)) {
        if (++count > options.limits.max_entries) {
            error = "the archive holds too many files";
            break;
        }
        if (e.link && options.links_left_out) ++*options.links_left_out;
        if (e.kind == Kind::Skip) continue;
        const fs::path rel(e.name);
        if (!make_folders(dest, e.kind == Kind::Dir ? rel : rel.parent_path(), folders)) {
            error = "could not create the folder for " + narrow(e.name);
            break;
        }
        if (e.kind == Kind::Dir) continue;
        if (e.encrypted) {
            error = locked(r.get(), options);
            if (!error.empty()) break;
        }
        const fs::path to = dest / rel;
        HANDLE h = CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            error = "could not create " + narrow(e.name);
            break;
        }
        files.push_back(to);
        error = copy_data(r.get(), h, total, archive_size, options, e);
        if (error.empty() && e.has_time && e.time > 0) {
            const uint64_t ticks = (static_cast<uint64_t>(e.time) + 11644473600ull) * 10'000'000ull;
            const FILETIME ft{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
            SetFileTime(h, nullptr, nullptr, &ft);
        }
        CloseHandle(h);
    }
    // A compressed run of zeros reads as a tar with nothing in it; do not call that a success.
    if (error.empty() && count == 0) error = "there is nothing in it to unpack";
    if (error.empty()) return {};
    for (const auto& f : files) fs::remove(f, ec);
    for (auto it = folders.rbegin(); it != folders.rend(); ++it) fs::remove(*it, ec);  // only empty folders go
    return error;
}

}  // namespace vc::archive
