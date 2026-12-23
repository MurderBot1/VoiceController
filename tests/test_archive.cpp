// The built-in unpacker (tools/archive.h). Fixtures are written with the same libarchive, in each format and compression.
#include <archive.h>
#include <archive_entry.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>

#include "test.h"
#include "tools/archive.h"

namespace fs = std::filesystem;
namespace arc = vc::archive;

namespace {
fs::path scratch() {
    fs::path d = fs::temp_directory_path() / L"vc_archive_test";
    fs::remove_all(d);
    fs::create_directories(d);
    return d;
}
std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

struct Member {
    std::string name, body;
    int type = AE_IFREG;
    std::string link;
};

using Setup = std::function<void(struct archive*)>;

fs::path make(const fs::path& at, const Setup& setup, const std::vector<Member>& members) {
    struct archive* a = archive_write_new();
    setup(a);
#ifdef _WIN32
    CHECK(archive_write_open_filename_w(a, at.c_str()) == ARCHIVE_OK);
#else
    CHECK(archive_write_open_filename(a, at.c_str()) == ARCHIVE_OK);
#endif
    for (const auto& m : members) {
        struct archive_entry* e = archive_entry_new();
        archive_entry_set_pathname_utf8(e, m.name.c_str());
        archive_entry_set_filetype(e, m.type);
        archive_entry_set_perm(e, 0644);
        archive_entry_set_size(e, m.type == AE_IFREG ? (la_int64_t)m.body.size() : 0);
        if (m.type == AE_IFLNK) archive_entry_set_symlink(e, m.link.c_str());
        CHECK(archive_write_header(a, e) >= ARCHIVE_WARN);
        if (m.type == AE_IFREG) CHECK(archive_write_data(a, m.body.data(), m.body.size()) == (la_ssize_t)m.body.size());
        archive_entry_free(e);
    }
    CHECK(archive_write_close(a) == ARCHIVE_OK);
    archive_write_free(a);
    return at;
}

const std::vector<Member> kTree = {{"top", "", AE_IFDIR}, {"top/one.txt", "first"}, {"top/sub/two.dll", std::string(70000, 'x')}};
}  // namespace

TEST(archive_unpacks_every_format) {
    const fs::path d = scratch();
    struct Case {
        const wchar_t* name;
        Setup setup;
    };
    auto tar = [](int (*filter)(struct archive*)) {
        return [filter](struct archive* a) {
            CHECK(archive_write_set_format_pax_restricted(a) == ARCHIVE_OK);
            if (filter) CHECK(filter(a) == ARCHIVE_OK);
        };
    };
    const std::vector<Case> cases = {
        {L"a.zip", [](struct archive* a) { archive_write_set_format_zip(a); }},
        {L"a.7z", [](struct archive* a) { archive_write_set_format_7zip(a); }},
        {L"a.tar", tar(nullptr)},
        {L"a.tar.gz", tar(archive_write_add_filter_gzip)},
        {L"a.tar.bz2", tar(archive_write_add_filter_bzip2)},
        {L"a.tar.xz", tar(archive_write_add_filter_xz)},
        {L"a.tar.zst", tar(archive_write_add_filter_zstd)},
        {L"a.tar.lz4", tar(archive_write_add_filter_lz4)},
        {L"a.tar.lzma", tar(archive_write_add_filter_lzma)},
        {L"a.iso", [](struct archive* a) { archive_write_set_format_iso9660(a); }},
        {L"a.cpio", [](struct archive* a) { archive_write_set_format_cpio_newc(a); }},
    };
    for (const auto& c : cases) {
        const fs::path file = make(d / c.name, c.setup, kTree);
        const fs::path out = d / L"out";
        const std::string error = arc::extract(file, out);
        if (!error.empty()) std::printf("  %ls: %s\n", c.name, error.c_str());
        CHECK(error.empty());
        CHECK(slurp(out / "top" / "one.txt") == "first");
        CHECK(slurp(out / "top" / "sub" / "two.dll") == std::string(70000, 'x'));
        std::vector<arc::Item> items;
        CHECK(arc::list(file, items).empty() && items.size() >= 2);
        fs::remove_all(out);
    }
    CHECK(arc::base_name(d / "a.tar.gz") == L"a" && arc::base_name(d / "a.7z") == L"a");

    // strip and the suffix filter, as the speech setup uses them
    arc::Options o;
    o.strip = 1;
    CHECK(arc::extract(d / "a.tar.bz2", d / "stripped", o).empty() && fs::exists(d / "stripped" / "sub" / "two.dll"));
    o = {};
    o.only_suffix = L".dll";
    o.check_first = false;
    CHECK(arc::extract(d / "a.tar.bz2", d / "dlls", o).empty());
    CHECK(fs::exists(d / "dlls" / "top" / "sub" / "two.dll") && !fs::exists(d / "dlls" / "top" / "one.txt"));
    fs::remove_all(d);
}

TEST(archive_unpacks_single_compressed_files) {
    const fs::path d = scratch();
    const std::vector<std::pair<const wchar_t*, int (*)(struct archive*)>> cases = {
        {L"notes.txt.gz", archive_write_add_filter_gzip},
        {L"notes.txt.bz2", archive_write_add_filter_bzip2},
        {L"notes.txt.xz", archive_write_add_filter_xz},
        {L"notes.txt.zst", archive_write_add_filter_zstd},
    };
    for (const auto& [name, filter] : cases) {
        const fs::path file = make(d / name, [f = filter](struct archive* a) { archive_write_set_format_raw(a), f(a); }, {{"notes.txt", "hello hello"}});
        const std::string error = arc::extract(file, d / L"out");
        if (!error.empty()) std::printf("  %ls: %s\n", name, error.c_str());
        CHECK(error.empty() && slurp(d / "out" / "notes.txt") == "hello hello");
        fs::remove_all(d / L"out");
    }
    // A name claiming to be compressed is not copied through as it is.
    std::ofstream(d / "fake.gz") << "plain text";
    CHECK(!arc::extract(d / "fake.gz", d / "none").empty() && !fs::exists(d / "none"));
    std::ofstream(d / "junk.7z") << "plain text";
    CHECK(!arc::extract(d / "junk.7z", d / "none").empty() && !fs::exists(d / "none"));
    fs::remove_all(d);
}

TEST(archive_password_zip) {
    const fs::path d = scratch();
    for (const char* method : {"zip:encryption=zipcrypt", "zip:encryption=aes256"}) {
        const fs::path file = make(d / "p.zip",
                                   [method](struct archive* a) {
                                       archive_write_set_format_zip(a);
                                       CHECK(archive_write_set_options(a, method) == ARCHIVE_OK);
                                       CHECK(archive_write_set_passphrase(a, "open sesame") == ARCHIVE_OK);
                                   },
                                   {{"secret.txt", "treasure"}});
        CHECK(arc::extract(file, d / "out").find("password") != std::string::npos && !fs::exists(d / "out"));
        arc::Options o;
        o.password = "wrong";
        CHECK(!arc::extract(file, d / "out", o).empty() && !fs::exists(d / "out"));
        o.password = "open sesame";
        CHECK(arc::extract(file, d / "out", o).empty() && slurp(d / "out" / "secret.txt") == "treasure");
        fs::remove_all(d / "out");
        fs::remove(file);
    }
    fs::remove_all(d);
}

TEST(archive_refuses_unsafe_tar_and_7z) {
    const fs::path d = scratch();
    const Setup tar = [](struct archive* a) { archive_write_set_format_pax_restricted(a), archive_write_add_filter_gzip(a); };
    const Setup seven = [](struct archive* a) { archive_write_set_format_7zip(a); };
    for (const auto& setup : {tar, seven}) {
        const fs::path escape = make(d / "bad", setup, {{"fine.txt", "1"}, {"../escape.txt", "2"}});
        CHECK(arc::extract(escape, d / "out").find("not safe") != std::string::npos);
        CHECK(!fs::exists(d / "out") && !fs::exists(d / "escape.txt"));
    }
    const fs::path link = make(d / "link.tar.gz", tar, {{"fine.txt", "1"}, {"way-out", "", AE_IFLNK, "C:/Windows"}});
    CHECK(arc::extract(link, d / "out").find("link") != std::string::npos && !fs::exists(d / "out"));
    std::vector<arc::Item> items;
    CHECK(arc::list(link, items).empty() && items.size() == 1);
    arc::Options o;
    int left_out = 0;
    o.skip_links = true;
    o.links_left_out = &left_out;
    CHECK(arc::extract(link, d / "out", o).empty() && fs::exists(d / "out" / "fine.txt") && !fs::exists(d / "out" / "way-out"));
    CHECK(left_out == 1);
    fs::remove_all(d / "out");

    // Limits hold even when the unpacked size is not known before unpacking.
    const fs::path bomb = make(d / "zeros.gz", [](struct archive* a) { archive_write_set_format_raw(a), archive_write_add_filter_gzip(a); },
                               {{"zeros", std::string(8 << 20, 'A')}});
    const fs::path blank = make(d / "blank.gz", [](struct archive* a) { archive_write_set_format_raw(a), archive_write_add_filter_gzip(a); },
                                {{"blank", std::string(1 << 20, '\0')}});
    CHECK(arc::extract(blank, d / "out").find("nothing") != std::string::npos && !fs::exists(d / "out"));
    arc::Options strict;
    strict.limits.ratio_floor_bytes = 1 << 20;
    CHECK(arc::extract(bomb, d / "out", strict).find("bomb") != std::string::npos && !fs::exists(d / "out"));
    arc::Options small;
    small.limits.max_total_bytes = 1 << 20;
    CHECK(!arc::extract(bomb, d / "out", small).empty() && !fs::exists(d / "out"));
    fs::remove_all(d);
}

#ifndef _WIN32
// The speech runtime packs name their libraries through symbolic links; only our own downloads get them.
TEST(archive_makes_safe_links_when_asked) {
    const fs::path d = scratch();
    const Setup tar = [](struct archive* a) { archive_write_set_format_pax_restricted(a), archive_write_add_filter_bzip2(a); };
    const fs::path pack = make(d / "pack.tar.bz2", tar, {{"p/lib/libx.so", "", AE_IFLNK, "libx.so.1"}, {"p/lib/libx.so.1", "code"}});
    arc::Options o;
    o.make_links = true;
    o.strip = 1;
    CHECK(arc::extract(pack, d / "out", o).empty());
    CHECK(fs::is_symlink(d / "out" / "lib" / "libx.so") && slurp(d / "out" / "lib" / "libx.so") == "code");

    for (const char* target : {"../../escape", "/etc/passwd", "a/../../b"}) {
        const fs::path bad = make(d / "bad.tar.bz2", tar, {{"fine", "1"}, {"way-out", "", AE_IFLNK, target}});
        arc::Options links;
        links.make_links = true;
        CHECK(arc::extract(bad, d / "none", links).find("unsafe") != std::string::npos && !fs::exists(d / "none"));
    }
    // Nothing is ever written through a link: the file with that name wins and the link is refused.
    const fs::path through = make(d / "through.tar.bz2", tar, {{"dir", "", AE_IFLNK, "other"}, {"dir/file", "x"}});
    arc::Options links;
    links.make_links = true;
    CHECK(!arc::extract(through, d / "none", links).empty() && !fs::exists(d / "none"));
    fs::remove_all(d);
}
#endif
