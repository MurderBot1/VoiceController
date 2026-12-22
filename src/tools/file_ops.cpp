#include "tools/file_ops.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <map>
#include <set>

#include "util.h"

namespace vc::tools::fileops {
namespace fs = std::filesystem;

namespace {

fs::path folder_by_id(const KNOWNFOLDERID& id) {
    PWSTR p = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) out = p;
    CoTaskMemFree(p);
    return out;
}

std::wstring key_of(const fs::path& p) {
    std::wstring s = p.lexically_normal().wstring();
    std::replace(s.begin(), s.end(), L'/', L'\\');
    while (!s.empty() && s.back() == L'\\') s.pop_back();
    if (!s.empty()) CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

// The path as typed plus what it really points at (short 8.3 names, junctions), so a check cannot be dodged.
std::vector<fs::path> spellings(const fs::path& p) {
    std::vector<fs::path> out{p};
    std::error_code ec;
    fs::path real = fs::weakly_canonical(p, ec);
    if (!ec) out.push_back(real);
    return out;
}

bool exists_any(const fs::path& p) {  // includes broken links
    std::error_code ec;
    auto st = fs::symlink_status(p, ec);
    return st.type() != fs::file_type::not_found && st.type() != fs::file_type::none;
}

}  // namespace

fs::path known_folder_path(const std::string& name) {
    std::string n = to_lower(name);
    if (n == "~" || n == "home") return folder_by_id(FOLDERID_Profile);
    if (n == "documents") return folder_by_id(FOLDERID_Documents);
    if (n == "downloads") return folder_by_id(FOLDERID_Downloads);
    if (n == "desktop") return folder_by_id(FOLDERID_Desktop);
    if (n == "pictures") return folder_by_id(FOLDERID_Pictures);
    if (n == "music") return folder_by_id(FOLDERID_Music);
    if (n == "videos") return folder_by_id(FOLDERID_Videos);
    return {};
}

fs::path resolve_path(const std::string& text, std::string& error) {
    std::string t = trim(text);
    if (t.size() >= 2 && t.front() == '"' && t.back() == '"') t = t.substr(1, t.size() - 2);
    if (t.empty()) { error = "Error: empty path"; return {}; }
    std::replace(t.begin(), t.end(), '/', '\\');
    if (t.rfind("\\\\?\\", 0) == 0 || t.rfind("\\\\.\\", 0) == 0) { error = "Error: device paths are not allowed"; return {}; }
    if (t.find_first_of("*?<>|\"") != std::string::npos || t.find(':', 2) != std::string::npos) {
        error = "Error: invalid character in path '" + t + "' (wildcards are not supported)";
        return {};
    }
    size_t sep = t.find('\\');
    std::string head = t.substr(0, sep);
    fs::path p = known_folder_path(head);
    if (!p.empty()) {
        if (sep != std::string::npos && sep + 1 < t.size()) p /= widen(t.substr(sep + 1));
    } else {
        p = widen(t);
        if (!p.is_absolute()) {
            error = "Error: give a full path, or start with documents, downloads, desktop, pictures, music or videos";
            return {};
        }
    }
    p = p.lexically_normal();
    if (!p.has_filename() && p != p.root_path()) p = p.parent_path();  // trailing separator
    for (const auto& part : p.relative_path()) {
        const std::wstring s = part.wstring();
        if (!s.empty() && (s.back() == L'.' || s.back() == L' ')) {
            error = "Error: names cannot end with a dot or space";
            return {};
        }
    }
    return p;
}

bool is_inside(const fs::path& child, const fs::path& parent) {
    std::wstring c = key_of(child), p = key_of(parent);
    if (p.empty() || c.size() < p.size() || c.compare(0, p.size(), p) != 0) return false;
    return c.size() == p.size() || c[p.size()] == L'\\';
}

bool in_system_area(const fs::path& p) {
    static const std::vector<fs::path> roots = {folder_by_id(FOLDERID_Windows), folder_by_id(FOLDERID_ProgramFiles),
                                                folder_by_id(FOLDERID_ProgramFilesX86)};
    for (const auto& s : spellings(p))
        for (const auto& r : roots)
            if (!r.empty() && is_inside(s, r)) return true;
    return false;
}

bool is_protected_item(const fs::path& p) {
    if (in_system_area(p)) return true;
    std::vector<fs::path> exact = {folder_by_id(FOLDERID_Profile),     folder_by_id(FOLDERID_UserProfiles),
                                   folder_by_id(FOLDERID_ProgramData), folder_by_id(FOLDERID_RoamingAppData),
                                   folder_by_id(FOLDERID_LocalAppData)};
    exact.push_back(folder_by_id(FOLDERID_LocalAppData).parent_path());
    for (const char* n : {"documents", "downloads", "desktop", "pictures", "music", "videos"}) exact.push_back(known_folder_path(n));
    for (const auto& s : spellings(p)) {
        if (s.relative_path().empty()) return true;  // a drive or share root
        for (const auto& e : exact)
            if (!e.empty() && key_of(s) == key_of(e)) return true;
    }
    return false;
}

bool is_executable_type(const fs::path& p) {
    static const std::set<std::wstring> ext = {
        L".exe",  L".com",  L".scr", L".pif", L".bat",   L".cmd",     L".ps1",       L".psm1",        L".psd1",  L".vbs",
        L".vbe",  L".js",   L".jse", L".wsf", L".wsh",   L".hta",     L".msi",       L".msp",         L".mst",   L".lnk",
        L".url",  L".reg",  L".jar", L".msc", L".cpl",   L".inf",     L".scf",       L".application", L".gadget",
        L".py",   L".pyw",  L".rb",  L".pl",  L".sh",    L".appref-ms", L".msix",    L".appx",        L".msixbundle",
        L".appxbundle", L".appinstaller", L".settingcontent-ms", L".dll", L".sys", L".chm", L".diagcab", L".iso", L".img",
        L".vhd",  L".vhdx", L".library-ms", L".search-ms"};
    std::wstring e = p.extension().wstring();
    if (!e.empty()) CharLowerBuffW(e.data(), (DWORD)e.size());
    return ext.count(e) > 0;
}

bool is_risky_destination(const fs::path& p) {
    if (is_executable_type(p)) return true;
    for (const auto& s : spellings(p)) {
        for (const auto& startup : {folder_by_id(FOLDERID_Startup), folder_by_id(FOLDERID_CommonStartup)})
            if (!startup.empty() && is_inside(s, startup)) return true;
    }
    return false;
}

static std::string check_transfer(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    if (!exists_any(from)) return "not found: " + narrow(from.wstring());
    if (exists_any(to)) return "something already exists at " + narrow(to.wstring()) + " (nothing is overwritten)";
    if (!fs::is_directory(to.parent_path(), ec)) return "destination folder does not exist: " + narrow(to.parent_path().wstring());
    if (in_system_area(to)) return "writing into Windows or Program Files is not allowed";
    if (fs::is_directory(from, ec) && is_inside(to, from)) return "a folder cannot go inside itself";
    return "";
}

std::string move_item(const fs::path& from, const fs::path& to) {
    // A case-only rename ("a.txt" -> "A.txt") is the one case where the destination legitimately "exists".
    const bool case_only = key_of(from) == key_of(to) && from.wstring() != to.wstring();
    if (is_protected_item(from)) return "that is a protected system or user folder: " + narrow(from.wstring());
    if (!case_only) {
        if (auto e = check_transfer(from, to); !e.empty()) return e;
    }
    // No MOVEFILE_REPLACE_EXISTING: Windows itself refuses to overwrite.
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_COPY_ALLOWED)) return "";
    DWORD err = GetLastError();
    if (err == ERROR_NOT_SAME_DEVICE || (err == ERROR_ACCESS_DENIED && from.root_name() != to.root_name()))
        return "a folder cannot be moved to another drive; copy it instead";
    if (err == ERROR_SHARING_VIOLATION) return "the file is in use";
    return "could not move (Windows error " + std::to_string(err) + ")";
}

std::string copy_item(const fs::path& from, const fs::path& to) {
    if (auto e = check_transfer(from, to); !e.empty()) return e;
    std::error_code ec;
    if (fs::is_directory(from, ec))
        fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::skip_symlinks, ec);
    else
        fs::copy_file(from, to, fs::copy_options::none, ec);
    return ec ? "could not copy (Windows error " + std::to_string(ec.value()) + ")" : "";
}

fs::path unique_path(const fs::path& p) {
    if (!exists_any(p)) return p;
    const std::wstring stem = p.stem().wstring(), ext = p.extension().wstring();
    for (int i = 2;; ++i) {
        fs::path c = p.parent_path() / (stem + L" (" + std::to_wstring(i) + L")" + ext);
        if (!exists_any(c)) return c;
    }
}

std::string category_of(const fs::path& file) {
    static const std::map<std::wstring, const char*> table = [] {
        std::map<std::wstring, const char*> m;
        auto add = [&](const char* cat, std::initializer_list<const wchar_t*> exts) {
            for (auto e : exts) m[e] = cat;
        };
        add("Images", {L".jpg", L".jpeg", L".png", L".gif", L".bmp", L".webp", L".heic", L".tif", L".tiff", L".svg", L".ico", L".raw", L".psd"});
        add("Videos", {L".mp4", L".mkv", L".mov", L".avi", L".wmv", L".webm", L".m4v", L".flv"});
        add("Music", {L".mp3", L".wav", L".flac", L".m4a", L".aac", L".ogg", L".opus", L".wma"});
        add("Documents", {L".pdf", L".doc", L".docx", L".txt", L".md", L".rtf", L".odt", L".xls", L".xlsx", L".ods", L".csv",
                          L".ppt", L".pptx", L".odp", L".epub"});
        add("Archives", {L".zip", L".7z", L".rar", L".tar", L".gz", L".bz2", L".xz"});
        add("Installers", {L".exe", L".msi", L".msix", L".appx", L".iso"});
        add("Code", {L".c", L".cpp", L".h", L".hpp", L".cs", L".java", L".py", L".js", L".ts", L".html", L".css", L".json", L".xml",
                     L".yaml", L".yml", L".ps1", L".bat", L".sh"});
        return m;
    }();
    std::wstring e = file.extension().wstring();
    if (!e.empty()) CharLowerBuffW(e.data(), (DWORD)e.size());
    auto it = table.find(e);
    return it == table.end() ? "" : it->second;
}

Plan plan_organise(const fs::path& folder) {
    Plan plan;
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) { plan.error = "Error: not a folder"; return plan; }
    bool forbidden = in_system_area(folder) || folder.relative_path().empty();
    for (const auto& f : {folder_by_id(FOLDERID_Profile), folder_by_id(FOLDERID_UserProfiles)})
        forbidden = forbidden || key_of(folder) == key_of(f);
    // AppData holds program state; only its Temp folder is fair game.
    const fs::path local = folder_by_id(FOLDERID_LocalAppData);
    forbidden = forbidden || (is_inside(folder, local.parent_path()) && !is_inside(folder, local / L"Temp"));
    if (forbidden) { plan.error = "Error: that folder is used by Windows or programs and will not be organised"; return plan; }
    if (fs::exists(folder / L".git", ec)) { plan.error = "Error: this is a code project (it has .git); organising would break it"; return plan; }

    std::vector<fs::path> files;
    for (auto it = fs::directory_iterator(folder, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::directory_iterator(); it.increment(ec)) {
        if (!it->is_directory(ec)) files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        const DWORD attr = GetFileAttributesW(f.c_str());
        const std::string cat = category_of(f);
        if (cat.empty() || (attr != INVALID_FILE_ATTRIBUTES && (attr & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))) {
            ++plan.left_alone;
            continue;
        }
        const fs::path dir = folder / widen(cat);
        if (fs::exists(dir, ec) && !fs::is_directory(dir, ec)) { ++plan.left_alone; continue; }
        plan.moves.push_back({f, unique_path(dir / f.filename()), cat});
    }
    return plan;
}

std::string summarize_plan(const Plan& plan, size_t max_lines) {
    std::map<std::string, size_t> counts;
    for (const auto& m : plan.moves) ++counts[m.category];
    std::string out = std::to_string(plan.moves.size()) + " file(s) to move";
    const char* sep = ": ";
    for (const auto& [cat, n] : counts) {
        out += sep + cat + " " + std::to_string(n);
        sep = ", ";
    }
    out += "; " + std::to_string(plan.left_alone) + " left where they are.";
    for (size_t i = 0; i < plan.moves.size() && i < max_lines; ++i)
        out += "\n" + narrow(plan.moves[i].from.filename().wstring()) + " -> " + plan.moves[i].category + "\\" +
               narrow(plan.moves[i].to.filename().wstring());
    if (max_lines && plan.moves.size() > max_lines) out += "\n... and " + std::to_string(plan.moves.size() - max_lines) + " more";
    return out;
}

int apply_plan(const Plan& plan, std::string& first_error) {
    int moved = 0;
    for (const auto& m : plan.moves) {
        std::error_code ec;
        fs::create_directory(m.to.parent_path(), ec);
        std::string e = move_item(m.from, unique_path(m.to));
        if (e.empty()) ++moved;
        else if (first_error.empty()) first_error = e;
    }
    return moved;
}

}  // namespace vc::tools::fileops
