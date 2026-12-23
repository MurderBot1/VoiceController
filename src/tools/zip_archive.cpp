#include "tools/zip_archive.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#include <miniz.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <ctime>
#include <set>

#include "tools/archive.h"
#include "util.h"

namespace vc::zip {
namespace {
namespace fs = std::filesystem;

bool stopped(const std::atomic<bool>* cancel) { return cancel && cancel->load(); }
std::string show(const fs::path& p) { return narrow(wide(p)); }

struct File {
    FILE* f = nullptr;
#ifdef _WIN32
    File(const fs::path& p, const char* mode) { _wfopen_s(&f, p.c_str(), widen(mode).c_str()); }
#else
    File(const fs::path& p, const char* mode) { f = std::fopen(p.c_str(), mode); }
#endif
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
#ifndef _WIN32
    std::error_code ec;
    return fs::is_symlink(fs::symlink_status(p, ec));
#else
    const DWORD a = GetFileAttributesW(p.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    WIN32_FIND_DATAW d{};
    HANDLE h = FindFirstFileW(p.c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return true;
    FindClose(h);
    return IsReparseTagNameSurrogate(d.dwReserved0);  // cloud placeholder files are reparse points but not links
#endif
}

time_t modified(const fs::path& p) {
#ifdef _WIN32
    struct __stat64 st{};
    return _wstat64(p.c_str(), &st) == 0 ? (time_t)st.st_mtime : 0;
#else
    struct stat st{};
    return stat(p.c_str(), &st) == 0 ? st.st_mtime : 0;
#endif
}

std::string collect(const fs::path& source, std::vector<Item>& out, const std::atomic<bool>* cancel) {
    std::error_code ec;
    const std::wstring top = wide(source.filename());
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
        if (!dir && !it->is_regular_file(ec)) continue;  // a pipe or socket would never end
        std::wstring below = wide(p.lexically_relative(source));
#ifdef _WIN32
        std::replace(below.begin(), below.end(), L'\\', L'/');
#endif
        const std::wstring rel = top + L"/" + below;
        out.push_back({p, dir ? rel + L"/" : rel, dir});
        if (out.size() > archive::Limits{}.max_entries) return "too many files";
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
        File in(item.path, "rb");
        std::error_code ec;
        const uint64_t size = fs::file_size(item.path, ec);
        if (!in.f || ec) return "could not read " + show(item.path);
        const MZ_TIME_T when = (MZ_TIME_T)modified(item.path);
        if (!mz_zip_writer_add_cfile(&z, name.c_str(), in.f, size, when ? &when : nullptr, nullptr, 0, (mz_uint)MZ_DEFAULT_COMPRESSION, nullptr, 0,
                                     nullptr, 0))
            return "could not add " + name + " (" + mz_zip_get_error_string(mz_zip_get_last_error(&z)) + ")";
    }
    return mz_zip_writer_finalize_archive(&z) ? std::string() : std::string("could not finish the zip");
}

}  // namespace

std::string create(const std::vector<fs::path>& sources, const fs::path& dest, const std::atomic<bool>* cancel) {
    std::vector<Item> items;
    std::set<std::wstring> tops;
    for (const auto& s : sources) {
        if (!tops.insert(lower(wide(s.filename()))).second) return "two of the items are both called " + show(s.filename());
        if (auto e = collect(s, items, cancel); !e.empty()) return e;
    }
    std::error_code ec;
    if (fs::exists(dest, ec)) return "the zip file already exists";
    File out(dest, "w+bx");  // x: fails rather than overwrite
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

}  // namespace vc::zip
