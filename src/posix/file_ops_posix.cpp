// tools/file_ops.h for macOS and Linux: the same rules as src/tools/file_ops.cpp (never overwrite, keep system folders
// and the user's own top folders, treat anything that runs with care), in the terms of these systems.
#include "tools/file_ops.h"

#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <set>

#include "tools/file_platform.h"
#include "util.h"

namespace vc::tools::fileops {
namespace fs = std::filesystem;

namespace {

fs::path home_dir() {
    if (const char* h = std::getenv("HOME"); h && *h == '/') return fs::path(h).lexically_normal();
    if (const passwd* pw = getpwuid(getuid()); pw && pw->pw_dir) return pw->pw_dir;
    return "/";
}

std::string without_trailing_slash(const fs::path& p) {
    std::string s = p.lexically_normal().string();
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
}

// macOS volumes ignore case unless set up otherwise.
std::string key_of(const fs::path& p) {
#ifdef __APPLE__
    return to_lower(without_trailing_slash(p));
#else
    return without_trailing_slash(p);
#endif
}

// The path as typed plus what it really points at (symlinks), so a check cannot be dodged.
std::vector<fs::path> spellings(const fs::path& p) {
    std::vector<fs::path> out{p};
    std::error_code ec;
    fs::path real = fs::weakly_canonical(p, ec);
    if (!ec) out.push_back(real);
    return out;
}

bool is_mount_point(const fs::path& p) {
    struct stat here{}, above{};
    if (lstat(p.c_str(), &here) != 0 || !S_ISDIR(here.st_mode)) return false;
    if (stat(p.parent_path().c_str(), &above) != 0) return false;
    return here.st_dev != above.st_dev;
}

bool equals_any(const fs::path& p, const std::vector<fs::path>& list) {
    for (const auto& e : list)
        if (!e.empty() && key_of(p) == key_of(e)) return true;
    return false;
}

fs::path xdg_user_dir(const char* key) {
#ifdef __APPLE__
    (void)key;
    return {};
#else
    const char* config = std::getenv("XDG_CONFIG_HOME");
    std::string text;
    if (!read_text_file((config && *config ? fs::path(config) : home_dir() / ".config") / "user-dirs.dirs", text)) return {};
    const std::string wanted = std::string("XDG_") + key + "_DIR=\"";
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const std::string line = trim(text.substr(at, end - at));
        at = end + 1;
        if (line.rfind(wanted, 0) != 0 || line.back() != '"' || line.size() <= wanted.size()) continue;
        std::string value = line.substr(wanted.size(), line.size() - wanted.size() - 1);
        if (value.rfind("$HOME", 0) == 0) value = home_dir().string() + value.substr(5);
        if (!value.empty() && value[0] == '/') return fs::path(without_trailing_slash(value));
    }
    return {};
#endif
}

}  // namespace

fs::path known_folder_path(const std::string& name) {
    const std::string n = to_lower(name);
    if (n == "~" || n == "home") return home_dir();
    struct Folder {
        const char *name, *key, *usual;
    };
    static const Folder folders[] = {
        {"documents", "DOCUMENTS", "Documents"}, {"downloads", "DOWNLOAD", "Downloads"}, {"desktop", "DESKTOP", "Desktop"},
        {"pictures", "PICTURES", "Pictures"},    {"music", "MUSIC", "Music"},
#ifdef __APPLE__
        {"videos", "VIDEOS", "Movies"},
#else
        {"videos", "VIDEOS", "Videos"},
#endif
    };
    for (const auto& f : folders) {
        if (n != f.name) continue;
        const fs::path set = xdg_user_dir(f.key);
        return set.empty() ? home_dir() / f.usual : set;
    }
    return {};
}

fs::path resolve_path(const std::string& text, std::string& error) {
    std::string t = trim(text);
    if (t.size() >= 2 && t.front() == '"' && t.back() == '"') t = t.substr(1, t.size() - 2);
    if (t.empty()) { error = "Error: empty path"; return {}; }
    for (const char c : t)
        if (static_cast<unsigned char>(c) < 32) { error = "Error: invalid character in path"; return {}; }
    const size_t sep = t.find_first_of("/\\");
    fs::path p = known_folder_path(t.substr(0, sep));
    if (!p.empty()) {
        if (sep != std::string::npos && sep + 1 < t.size()) {
            std::string rest = t.substr(sep + 1);
            std::replace(rest.begin(), rest.end(), '\\', '/');  // skills written on Windows
            p /= rest.substr(std::min(rest.find_first_not_of('/'), rest.size()));
        }
    } else {
        p = t;
        if (!p.is_absolute()) {
            error = "Error: give a full path, or start with documents, downloads, desktop, pictures, music or videos";
            return {};
        }
    }
    p = fs::path(without_trailing_slash(p));
    // Such characters are allowed in names here, so only a path that matches nothing is taken for a wildcard.
    if (p.string().find_first_of("*?") != std::string::npos && !exists_any(p)) {
        error = "Error: nothing is called '" + p.string() + "' (wildcards are not supported)";
        return {};
    }
    return p;
}

bool is_inside(const fs::path& child, const fs::path& parent) {
    const std::string c = key_of(child), p = key_of(parent);
    if (p.empty() || c.size() < p.size() || c.compare(0, p.size(), p) != 0) return false;
    return p == "/" || c.size() == p.size() || c[p.size()] == '/';
}

bool in_system_area(const fs::path& p) {
    static const char* roots[] = {
#ifdef __APPLE__
        "/System", "/Library", "/Applications", "/usr", "/bin", "/sbin", "/opt", "/dev", "/cores", "/etc", "/private/etc",
        "/var/db", "/private/var/db", "/var/root", "/private/var/root", "/var/log", "/private/var/log",
#else
        "/usr", "/bin", "/sbin", "/lib", "/lib32", "/lib64", "/libx32", "/etc", "/boot", "/dev", "/proc", "/sys", "/opt",
        "/snap", "/var/lib", "/var/log", "/var/cache", "/var/spool",
#endif
    };
    for (const auto& s : spellings(p)) {
        for (const char* r : roots)
            if (is_inside(s, r)) return true;
        if (home_dir() != "/root" && is_inside(s, "/root")) return true;
    }
    return false;
}

bool is_protected_item(const fs::path& p) {
    if (in_system_area(p)) return true;
    const fs::path home = home_dir();
    std::vector<fs::path> exact = {home,          home.parent_path(), "/home",    "/Users",   "/Volumes", "/media",
                                   "/mnt",        "/tmp",             "/private", "/var",     "/private/tmp",
                                   "/private/var"};
    for (const char* n : {"documents", "downloads", "desktop", "pictures", "music", "videos"}) exact.push_back(known_folder_path(n));
    for (const char* n : {".config", ".local", ".local/share", ".cache", "Library", "Library/Application Support",
                          "Library/Preferences", ".Trash", ".local/share/Trash"})
        exact.push_back(home / n);
    for (const auto& s : spellings(p))
        if (s.relative_path().empty() || equals_any(s, exact) || is_mount_point(s)) return true;
    return false;
}

bool is_executable_type(const fs::path& p) {
    static const std::set<std::string> ext = {
        ".app", ".command", ".tool", ".sh", ".bash", ".zsh", ".fish", ".csh", ".ksh", ".scpt", ".scptd", ".applescript",
        ".workflow", ".action", ".pkg", ".mpkg", ".dmg", ".terminal", ".webloc", ".inetloc", ".fileloc", ".prefpane",
        ".mobileconfig", ".saver", ".qlgenerator", ".plugin", ".kext", ".dylib", ".so", ".desktop", ".run", ".bin",
        ".appimage", ".deb", ".rpm", ".snap", ".flatpakref", ".flatpakrepo", ".service", ".timer", ".py", ".pyw",
        ".rb", ".pl", ".js", ".jar", ".iso", ".img", ".exe", ".com", ".scr", ".bat", ".cmd", ".ps1", ".msi", ".lnk",
        ".url", ".reg", ".vbs"};
    if (ext.count(to_lower(p.extension().string())) > 0) return true;
    struct stat st{};  // and whatever is marked as a program
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0;
}

bool is_risky_destination(const fs::path& p) {
    if (is_executable_type(p)) return true;
    static const std::set<std::string> startup_files = {
        ".bashrc", ".bash_profile", ".bash_login", ".bash_logout", ".profile", ".zshrc", ".zshenv", ".zprofile",
        ".zlogin", ".xinitrc", ".xprofile", ".xsession", "authorized_keys"};
    if (startup_files.count(to_lower(p.filename().string()))) return true;
    const fs::path home = home_dir();
    std::vector<fs::path> run_from = {home / ".config/autostart",       home / ".config/systemd",
                                      home / ".local/share/systemd",    home / ".local/share/applications",
                                      home / ".config/fish",            home / ".local/bin",
                                      home / "bin",                     home / "Library/LaunchAgents",
                                      home / "Library/LaunchDaemons"};
    if (const char* config = std::getenv("XDG_CONFIG_HOME"); config && *config)
        run_from.push_back(fs::path(config) / "autostart");
    for (const auto& s : spellings(p))
        for (const auto& dir : run_from)
            if (is_inside(s, dir)) return true;
    return false;
}

static std::string check_transfer(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    if (!exists_any(from)) return "not found: " + from.string();
    if (exists_any(to)) return "something already exists at " + to.string() + " (nothing is overwritten)";
    if (!fs::is_directory(to.parent_path(), ec)) return "destination folder does not exist: " + to.parent_path().string();
    if (in_system_area(to)) return fileplatform::kSystemWrite;
    if (fs::is_directory(from, ec) && is_inside(to, from)) return "a folder cannot go inside itself";
    return "";
}

// rename() replaces what is there; these variants refuse instead. Returns 0 or errno.
static int rename_new(const fs::path& from, const fs::path& to) {
#ifdef __APPLE__
    if (renamex_np(from.c_str(), to.c_str(), RENAME_EXCL) == 0) return 0;
#else
    if (renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) return 0;
#endif
    if (errno != EINVAL && errno != ENOTSUP && errno != ENOSYS) return errno;
    // A filesystem without that: a hard link also refuses to replace.
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(from, ec))) {
        if (link(from.c_str(), to.c_str()) == 0) return unlink(from.c_str()) == 0 ? 0 : errno;
        if (errno == EEXIST || errno == EXDEV) return errno;
    }
    if (exists_any(to)) return EEXIST;
    return rename(from.c_str(), to.c_str()) == 0 ? 0 : errno;
}

std::string move_item(const fs::path& from, const fs::path& to) {
    // A case-only rename ("a.txt" -> "A.txt") is the one case where the destination legitimately "exists".
    std::error_code ec;
    const bool case_only = key_of(from) == key_of(to) && from.string() != to.string() &&
                           (!exists_any(to) || fs::equivalent(from, to, ec));
    if (is_protected_item(from)) return "that is a protected system or user folder: " + from.string();
    if (!case_only)
        if (auto e = check_transfer(from, to); !e.empty()) return e;
    const int err = case_only ? (rename(from.c_str(), to.c_str()) == 0 ? 0 : errno) : rename_new(from, to);
    if (err == 0) return "";
    if (err == EXDEV) {
        const auto status = fs::symlink_status(from, ec);
        if (fs::is_directory(status)) return "a folder cannot be moved to another drive; copy it instead";
        if (fs::is_symlink(status)) fs::copy_symlink(from, to, ec);
        else if (fs::is_regular_file(status)) fs::copy_file(from, to, fs::copy_options::none, ec);
        else return "only files and folders can be moved";
        if (ec) return "could not move (" + ec.message() + ")";
        std::error_code time_ec;
        if (fs::is_regular_file(status)) fs::last_write_time(to, fs::last_write_time(from, time_ec), time_ec);
        if (fs::remove(from, ec) && !ec) return "";
        fs::remove(to, time_ec);
        return "could not move (" + ec.message() + ")";
    }
    if (err == EEXIST || err == ENOTEMPTY) return "something already exists at " + to.string() + " (nothing is overwritten)";
    return std::string("could not move (") + std::strerror(err) + ")";
}

std::string copy_item(const fs::path& from, const fs::path& to) {
    if (auto e = check_transfer(from, to); !e.empty()) return e;
    std::error_code ec;
    const auto status = fs::status(from, ec);
    if (fs::is_directory(status))  // links inside are copied as links (app bundles need them), never followed
        fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
    else if (fs::is_regular_file(status))
        fs::copy_file(from, to, fs::copy_options::none, ec);
    else
        return "only files and folders can be copied";
    return ec ? "could not copy (" + ec.message() + ")" : "";
}

Plan plan_organise(const fs::path& folder) {
    Plan plan;
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) { plan.error = "Error: not a folder"; return plan; }
    const fs::path home = home_dir();
    bool forbidden = false;
    for (const auto& s : spellings(folder)) {
        forbidden = forbidden || s.relative_path().empty() || in_system_area(s) || is_mount_point(s) ||
                    equals_any(s, {home, home.parent_path(), "/home", "/Users", "/Volumes"}) || is_inside(s, home / "Library");
        // Hidden folders hold program state, and application bundles are programs.
        const fs::path seen = is_inside(s, home) ? s.lexically_relative(home) : s.relative_path();
        for (const auto& part : seen) {
            const std::string name = part.string();
            forbidden = forbidden || (name.size() > 1 && name[0] == '.' && name != "..") || to_lower(part.extension().string()) == ".app";
        }
    }
    if (forbidden) { plan.error = "Error: that folder is used by the system or programs and will not be organised"; return plan; }
    if (fs::exists(folder / ".git", ec)) { plan.error = "Error: this is a code project (it has .git); organising would break it"; return plan; }

    std::vector<fs::path> files;
    for (auto it = fs::directory_iterator(folder, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code each;
        if (!it->is_directory(each)) files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        struct stat st{};
        bool hidden = f.filename().string().rfind('.', 0) == 0 || lstat(f.c_str(), &st) != 0 || !S_ISREG(st.st_mode);
#ifdef __APPLE__
        hidden = hidden || (st.st_flags & UF_HIDDEN);
#endif
        const std::string cat = category_of(f);
        if (cat.empty() || hidden) {
            ++plan.left_alone;
            continue;
        }
        const fs::path dir = folder / cat;
        if (exists_any(dir) && !fs::is_directory(dir, ec)) { ++plan.left_alone; continue; }
        plan.moves.push_back({f, unique_path(dir / f.filename()), cat});
    }
    return plan;
}

}  // namespace vc::tools::fileops

namespace vc::tools::fileplatform {

bool opens_without_asking(const std::filesystem::path& p) {
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) return true;
    const std::filesystem::path real = std::filesystem::weakly_canonical(p, ec);
    return !fileops::is_executable_type(p) && !fileops::is_executable_type(real);
}

}  // namespace vc::tools::fileplatform
