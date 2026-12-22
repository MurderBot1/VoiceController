#include "tools/zip_archive.h"

#include <windows.h>

#include <miniz.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <set>

#include "util.h"

namespace vc::zip {
namespace {
namespace fs = std::filesystem;

bool stopped(const std::atomic<bool>* cancel) { return cancel && cancel->load(); }
std::string show(const fs::path& p) { return narrow(p.wstring()); }

struct File {
    FILE* f = nullptr;
    File(const fs::path& p, const wchar_t* mode) { _wfopen_s(&f, p.c_str(), mode); }
    ~File() { close(); }
    bool close() {
        const bool ok = !f || std::fclose(f) == 0;
        f = nullptr;
        return ok;
    }
};

std::wstring lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return (wchar_t)std::towlower(c); });
    return s;
}

// ---- creating -------------------------------------------------------------------------------------------------

struct Item {
    fs::path path;
    std::wstring name;  // inside the zip, "/" separated; folders end with "/"
    bool dir = false;
};

// Symbolic links and junctions are left out: following one could pull in anything on the disk.
bool is_link(const fs::path& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    WIN32_FIND_DATAW d{};
    HANDLE h = FindFirstFileW(p.c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return true;
    FindClose(h);
    return IsReparseTagNameSurrogate(d.dwReserved0);  // cloud placeholder files are reparse points but not links
}

std::string collect(const fs::path& source, std::vector<Item>& out, const std::atomic<bool>* cancel) {
    std::error_code ec;
    const std::wstring top = source.filename().wstring();
    if (is_link(source)) return show(source) + " is a link, which is not added to zips";
    if (!fs::is_directory(source, ec)) {
        out.push_back({source, top, false});
        return {};
    }
    out.push_back({source, top + L"/", true});
    for (fs::recursive_directory_iterator it(source, ec), end; !ec && it != end; it.increment(ec)) {
        if (stopped(cancel)) return "stopped";
        const fs::path& p = it->path();
        const bool dir = it->is_directory(ec);
        if (is_link(p)) {
            if (dir) it.disable_recursion_pending();
            continue;
        }
        const std::wstring rel = top + L"/" + p.lexically_relative(source).generic_wstring();
        out.push_back({p, dir ? rel + L"/" : rel, dir});
        if (out.size() > Limits{}.max_entries) return "too many files";
    }
    return ec ? "could not read everything in " + show(source) : std::string();
}

std::string write_zip(mz_zip_archive& z, const std::vector<Item>& items, const std::atomic<bool>* cancel) {
    for (const auto& item : items) {
        if (stopped(cancel)) return "stopped";
        const std::string name = narrow(item.name);
        if (item.dir) {
            if (!mz_zip_writer_add_mem(&z, name.c_str(), nullptr, 0, (mz_uint)MZ_DEFAULT_COMPRESSION)) return "could not add " + name;
            continue;
        }
        File in(item.path, L"rb");
        std::error_code ec;
        const uint64_t size = fs::file_size(item.path, ec);
        if (!in.f || ec) return "could not read " + show(item.path);
        struct __stat64 st{};
        const MZ_TIME_T when = _wstat64(item.path.c_str(), &st) == 0 ? (MZ_TIME_T)st.st_mtime : 0;
        if (!mz_zip_writer_add_cfile(&z, name.c_str(), in.f, size, when ? &when : nullptr, nullptr, 0, (mz_uint)MZ_DEFAULT_COMPRESSION, nullptr, 0,
                                     nullptr, 0))
            return "could not add " + name + " (" + mz_zip_get_error_string(mz_zip_get_last_error(&z)) + ")";
    }
    return mz_zip_writer_finalize_archive(&z) ? std::string() : std::string("could not finish the zip");
}

// ---- extracting -----------------------------------------------------------------------------------------------

struct Entry {
    mz_uint index;
    std::wstring name;
    bool dir;
    uint64_t size;
    MZ_TIME_T time;
};

// Names without the UTF-8 flag are in the old DOS code page.
std::wstring entry_name(const mz_zip_archive_file_stat& st) {
    const UINT page = (st.m_bit_flag & 0x800) ? CP_UTF8 : 437;
    const int n = MultiByteToWideChar(page, 0, st.m_filename, -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring w(n - 1, L'\0');
    MultiByteToWideChar(page, 0, st.m_filename, -1, w.data(), n);
    std::replace(w.begin(), w.end(), L'\\', L'/');
    return w;
}

// Reads the whole directory and refuses the archive if anything in it is unsafe.
std::string check(mz_zip_archive& z, uint64_t archive_size, const Limits& limits, std::vector<Entry>& out) {
    const mz_uint n = mz_zip_reader_get_num_files(&z);
    if (n > limits.max_entries) return "the archive holds too many files";
    uint64_t total = 0;
    std::set<std::wstring> files;
    for (mz_uint i = 0; i < n; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st)) return "the archive is damaged";
        // miniz cuts a name that does not fit its buffer.
        if (mz_zip_reader_get_filename(&z, i, nullptr, 0) > sizeof(st.m_filename)) return "a file name in it is too long";
        Entry e{i, entry_name(st), st.m_is_directory != 0, st.m_uncomp_size, st.m_time};
        if (!safe_entry_name(e.name)) return "it holds a file name that is not safe to unpack: " + narrow(e.name);
        const bool unix_link = (st.m_version_made_by >> 8) == 3 && ((st.m_external_attr >> 16) & 0170000) == 0120000;
        if (unix_link) return "it holds a symbolic link, which is not unpacked";
        if (st.m_is_encrypted) return "it is password protected";
        if (!e.dir && !st.m_is_supported) return "it uses a compression method this app cannot read";
        if (!e.dir) {
            if (e.size > limits.max_total_bytes - total) return "it unpacks to more than is allowed";
            total += e.size;
            if (!files.insert(lower(e.name)).second) return "it holds the same file name twice: " + narrow(e.name);
        }
        out.push_back(std::move(e));
    }
    if (total > limits.ratio_floor_bytes && total / (std::max)(archive_size, uint64_t(1)) >= limits.max_ratio)
        return "it unpacks to vastly more than its size (a possible zip bomb)";
    return {};
}

struct Sink {
    HANDLE h;
    uint64_t left;
    const std::atomic<bool>* cancel;
};
size_t write_chunk(void* opaque, mz_uint64, const void* data, size_t n) {
    auto* s = static_cast<Sink*>(opaque);
    DWORD written = 0;
    // Never more than the directory promised, which is what the limits were checked against.
    if (n > s->left || stopped(s->cancel) || !WriteFile(s->h, data, (DWORD)n, &written, nullptr) || written != n) return 0;
    s->left -= n;
    return n;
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

std::string create(const std::vector<fs::path>& sources, const fs::path& dest, const std::atomic<bool>* cancel) {
    std::vector<Item> items;
    std::set<std::wstring> tops;
    for (const auto& s : sources) {
        if (!tops.insert(lower(s.filename().wstring())).second) return "two of the items are both called " + show(s.filename());
        if (auto e = collect(s, items, cancel); !e.empty()) return e;
    }
    std::error_code ec;
    if (fs::exists(dest, ec)) return "the zip file already exists";
    File out(dest, L"w+bx");  // x: fails rather than overwrite
    if (!out.f) return "could not create " + show(dest);
    mz_zip_archive z{};
    std::string error = "could not start the zip";
    if (mz_zip_writer_init_cfile(&z, out.f, 0)) {
        error = write_zip(z, items, cancel);
        mz_zip_writer_end(&z);
    }
    if (!out.close() && error.empty()) error = "could not finish writing the zip";
    if (!error.empty()) fs::remove(dest, ec);  // the partial archive made above
    return error;
}

std::string extract(const fs::path& archive, const fs::path& dest, const Limits& limits, const std::atomic<bool>* cancel) {
    File in(archive, L"rb");
    if (!in.f) return "could not read the archive";
    std::error_code ec;
    const uint64_t archive_size = fs::file_size(archive, ec);
    mz_zip_archive z{};
    if (ec || !mz_zip_reader_init_cfile(&z, in.f, archive_size, 0)) return "not a zip file, or a damaged one";
    struct End {
        mz_zip_archive* z;
        ~End() { mz_zip_reader_end(z); }
    } end{&z};

    std::vector<Entry> entries;
    if (auto e = check(z, archive_size, limits, entries); !e.empty()) return e;

    std::vector<fs::path> folders, files;  // what this call created, so a failure can take exactly that away
    const bool existed = fs::exists(dest, ec);
    if (existed && !(fs::is_directory(dest, ec) && fs::is_empty(dest, ec))) return "the destination is not an empty folder";
    if (!existed) {
        if (!fs::create_directories(dest, ec) || ec) return "cannot create " + show(dest);
        folders.push_back(dest);
    }
    uint64_t total = 0;
    for (const auto& e : entries) total += e.dir ? 0 : e.size;
    const fs::space_info space = fs::space(dest, ec);

    std::string error;
    if (!ec && space.available != static_cast<uintmax_t>(-1) && total > space.available) error = "there is not enough free space";
    for (const auto& e : entries) {
        if (!error.empty()) break;
        if (stopped(cancel)) {
            error = "stopped";
            break;
        }
        const fs::path rel(e.name);
        const fs::path to = dest / rel;
        if (!make_folders(dest, e.dir ? rel : rel.parent_path(), folders)) {
            error = "could not create the folder for " + narrow(e.name);
            break;
        }
        if (e.dir) continue;
        HANDLE h = CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            error = "could not create " + narrow(e.name);
            break;
        }
        files.push_back(to);
        Sink sink{h, e.size, cancel};
        const bool ok = mz_zip_reader_extract_to_callback(&z, e.index, write_chunk, &sink, 0) && sink.left == 0;
        if (ok && e.time > 0) {
            const uint64_t ticks = (static_cast<uint64_t>(e.time) + 11644473600ull) * 10'000'000ull;
            const FILETIME ft{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
            SetFileTime(h, nullptr, nullptr, &ft);
        }
        CloseHandle(h);
        if (!ok) error = stopped(cancel) ? std::string("stopped") : "could not unpack " + narrow(e.name) + " (damaged?)";
    }
    if (error.empty()) return {};
    for (const auto& f : files) fs::remove(f, ec);
    for (auto it = folders.rbegin(); it != folders.rend(); ++it) fs::remove(*it, ec);  // only empty folders go
    return error;
}

}  // namespace vc::zip
