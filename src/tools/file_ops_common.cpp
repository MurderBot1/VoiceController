// The parts of tools/file_ops.h that are the same on every OS.
#include "tools/file_ops.h"

#include <cwctype>
#include <map>

#include "util.h"

namespace vc::tools::fileops {
namespace fs = std::filesystem;

bool exists_any(const fs::path& p) {
    std::error_code ec;
    auto st = fs::symlink_status(p, ec);
    return st.type() != fs::file_type::not_found && st.type() != fs::file_type::none;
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
#ifndef _WIN32
        add("Installers", {L".dmg", L".pkg", L".deb", L".rpm", L".appimage"});
#endif
        add("Code", {L".c", L".cpp", L".h", L".hpp", L".cs", L".java", L".py", L".js", L".ts", L".html", L".css", L".json", L".xml",
                     L".yaml", L".yml", L".ps1", L".bat", L".sh"});
        return m;
    }();
    std::wstring e = file.extension().wstring();
    for (wchar_t& c : e) c = (wchar_t)std::towlower(c);
    auto it = table.find(e);
    return it == table.end() ? "" : it->second;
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
        out += "\n" + narrow(plan.moves[i].from.filename().wstring()) + " -> " + plan.moves[i].category +
               static_cast<char>(fs::path::preferred_separator) +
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
