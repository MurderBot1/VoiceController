// Clipboard & files: get_clipboard, set_clipboard, search_files, read_file, write_note
#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <chrono>
#include <fstream>

#include "tools/builtin.h"
#include "tools/win_util.h"
#include "util.h"

namespace vc::tools {
namespace fs = std::filesystem;

namespace {

bool open_clipboard() {
    for (int i = 0; i < 10; ++i) {
        if (OpenClipboard(nullptr)) return true;
        Sleep(20);
    }
    return false;
}

fs::path known_folder(const std::string& name) {
    KNOWNFOLDERID id = FOLDERID_Profile;
    std::string n = to_lower(name);
    if (n == "documents") id = FOLDERID_Documents;
    else if (n == "downloads") id = FOLDERID_Downloads;
    else if (n == "desktop") id = FOLDERID_Desktop;
    else if (n == "pictures") id = FOLDERID_Pictures;
    else if (n == "music") id = FOLDERID_Music;
    else if (n == "videos") id = FOLDERID_Videos;
    PWSTR p = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) out = p;
    CoTaskMemFree(p);
    return out;
}

fs::path resolve_folder(const std::string& folder) {
    if (folder.empty()) return known_folder("");
    auto kf = known_folder(folder);
    std::string n = to_lower(folder);
    if (n == "documents" || n == "downloads" || n == "desktop" || n == "pictures" || n == "music" || n == "videos") return kf;
    fs::path p = widen(folder);
    std::error_code ec;
    return fs::is_directory(p, ec) ? p : known_folder("");
}

}  // namespace

void register_file_tools(Registry& r) {
    r.add({"get_clipboard", "Read the text currently on the clipboard.", schema_object(json::object()), Tier::Safe,
           [](const json&) -> std::string {
               if (!open_clipboard()) return "Error: clipboard is busy";
               std::string out;
               if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                   if (auto* p = static_cast<const wchar_t*>(GlobalLock(h))) { out = narrow(p); GlobalUnlock(h); }
               }
               CloseClipboard();
               return out.empty() ? "The clipboard has no text" : clip(out, 2000);
           },
           nullptr});

    r.add({"set_clipboard", "Put text on the clipboard.", schema_object({{"text", prop_string("Text to copy")}}, {"text"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::wstring w = widen(a.value("text", ""));
               if (!open_clipboard()) return "Error: clipboard is busy";
               EmptyClipboard();
               HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
               if (g) {
                   memcpy(GlobalLock(g), w.c_str(), (w.size() + 1) * sizeof(wchar_t));
                   GlobalUnlock(g);
                   SetClipboardData(CF_UNICODETEXT, g);
               }
               CloseClipboard();
               return g ? "Copied to the clipboard" : "Error: out of memory";
           },
           nullptr});

    r.add({"search_files", "Find files by (part of) name. Searches Documents/Downloads/Desktop/etc. or a given folder.",
           schema_object({{"query", prop_string("Part of the file name")},
                          {"folder", prop_string("documents, downloads, desktop, pictures, music, videos, or a full folder path; default: user profile")}},
                         {"query"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string q = to_lower(trim(a.value("query", "")));
               if (q.empty()) return "Error: empty query";
               fs::path root = resolve_folder(a.value("folder", ""));
               std::vector<fs::path> hits;
               auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
               std::error_code ec;
               for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
                    it != fs::recursive_directory_iterator(); it.increment(ec)) {
                   if (ec) { ec.clear(); continue; }
                   if (std::chrono::steady_clock::now() > deadline || hits.size() >= 15) break;
                   std::string name = to_lower(it->path().filename().string());
                   if (it.depth() > 6 || name == "appdata" || name == "node_modules" || name == ".git") {
                       it.disable_recursion_pending();
                       continue;
                   }
                   if (name.find(q) != std::string::npos) hits.push_back(it->path());
               }
               if (hits.empty()) return "No files matching '" + q + "' under " + root.string();
               std::string out;
               for (auto& h : hits) out += h.string() + "\n";
               return out;
           },
           nullptr});

    r.add({"read_file", "Read the text of a small text file (max ~4000 characters returned).",
           schema_object({{"path", prop_string("Full path of the file")}}, {"path"}), Tier::Moderate,
           [](const json& a) -> std::string {
               fs::path p = widen(a.value("path", ""));
               std::error_code ec;
               if (!fs::is_regular_file(p, ec)) return "Error: file not found";
               if (fs::file_size(p, ec) > 2 * 1024 * 1024) return "Error: file is larger than 2 MB";
               std::string data;
               if (!read_text_file(p, data)) return "Error: cannot read the file";
               if (data.find('\0') != std::string::npos) return "Error: this looks like a binary file";
               return clip(data, 4000);
           },
           nullptr});

    r.add({"write_note", "Save a quick note to a text file in Documents\\VoiceController Notes.",
           schema_object({{"text", prop_string("The note text")}, {"title", prop_string("Optional short title / file name")}}, {"text"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               std::string text = a.value("text", "");
               if (text.empty()) return "Error: empty note";
               fs::path dir = known_folder("documents") / L"VoiceController Notes";
               std::error_code ec;
               fs::create_directories(dir, ec);
               std::string title = a.value("title", "");
               std::string safe;
               for (char c : title) if (isalnum((unsigned char)c) || c == ' ' || c == '-' || c == '_') safe += c;
               SYSTEMTIME st;
               GetLocalTime(&st);
               char stamp[64];
               snprintf(stamp, sizeof(stamp), "%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
               fs::path file = dir / widen((safe.empty() ? std::string("Notes ") + stamp : safe) + ".txt");
               std::ofstream f(file, std::ios::app | std::ios::binary);
               if (!f) return "Error: cannot write the note";
               char hm[32];
               snprintf(hm, sizeof(hm), "[%02d:%02d] ", st.wHour, st.wMinute);
               f << hm << text << "\r\n";
               return "Saved note to " + file.string();
           },
           nullptr});
}

}  // namespace vc::tools
