// Apps & windows: open_app, list_windows, focus_window, window_action, close_app
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <algorithm>
#include <map>
#include <thread>

#include "tools/builtin.h"
#include "tools/win_util.h"
#include "util.h"

using Microsoft::WRL::ComPtr;

namespace vc::tools {
namespace fs = std::filesystem;

namespace {

const std::map<std::string, std::wstring>& aliases() {
    static const std::map<std::string, std::wstring> m = {
        {"notepad", L"notepad.exe"}, {"calculator", L"calc.exe"}, {"calc", L"calc.exe"},
        {"paint", L"mspaint.exe"}, {"file explorer", L"explorer.exe"}, {"explorer", L"explorer.exe"},
        {"files", L"explorer.exe"}, {"task manager", L"taskmgr.exe"}, {"command prompt", L"cmd.exe"},
        {"cmd", L"cmd.exe"}, {"terminal", L"wt.exe"}, {"windows terminal", L"wt.exe"}, {"powershell", L"powershell.exe"},
        {"settings", L"ms-settings:"}, {"windows settings", L"ms-settings:"}, {"control panel", L"control.exe"},
        {"edge", L"msedge.exe"},
        {"microsoft edge", L"msedge.exe"}, {"chrome", L"chrome.exe"}, {"google chrome", L"chrome.exe"},
        {"firefox", L"firefox.exe"}, {"word", L"winword.exe"}, {"excel", L"excel.exe"}, {"powerpoint", L"powerpnt.exe"},
        {"outlook", L"outlook.exe"}, {"vs code", L"code"}, {"vscode", L"code"}, {"visual studio code", L"code"},
        {"registry editor", L"regedit.exe"}, {"device manager", L"devmgmt.msc"},
    };
    return m;
}

bool shell_open(const std::wstring& target, const std::wstring& args = L"") {
    HINSTANCE r = ShellExecuteW(nullptr, L"open", target.c_str(), args.empty() ? nullptr : args.c_str(), nullptr, SW_SHOWNORMAL);
    return (INT_PTR)r > 32;
}

// Search Start Menu shortcuts for a name (desktop apps).
bool open_from_start_menu(const std::string& name) {
    std::string q = to_lower(name);
    std::vector<fs::path> roots;
    wchar_t buf[MAX_PATH];
    if (GetEnvironmentVariableW(L"ProgramData", buf, MAX_PATH)) roots.push_back(fs::path(buf) / L"Microsoft/Windows/Start Menu/Programs");
    if (GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH)) roots.push_back(fs::path(buf) / L"Microsoft/Windows/Start Menu/Programs");
    fs::path best;
    size_t best_len = SIZE_MAX;
    for (auto& root : roots) {
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) break;
            if (!it->is_regular_file(ec) || to_lower(it->path().extension().string()) != ".lnk") continue;
            std::string stem = to_lower(it->path().stem().string());
            if (stem.find(q) != std::string::npos && stem.size() < best_len && stem.find("uninstall") == std::string::npos) {
                best = it->path();
                best_len = stem.size();
            }
        }
    }
    return !best.empty() && shell_open(best.wstring());
}

// Store/UWP apps: the shell's Apps folder lists every one with its display name and AppUserModelID.
std::wstring store_app_id(const std::string& name) {
    const std::string q = to_lower(name);
    std::wstring best;
    size_t best_len = SIZE_MAX;
    std::thread([&] {  // the shell wants a single-threaded apartment
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return;
        {
            ComPtr<IShellItem> folder;
            ComPtr<IEnumShellItems> items;
            if (SUCCEEDED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&folder))) &&
                SUCCEEDED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&items)))) {
                ComPtr<IShellItem> item;
                while (items->Next(1, item.ReleaseAndGetAddressOf(), nullptr) == S_OK) {
                    PWSTR shown = nullptr, id = nullptr;
                    if (FAILED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &shown))) continue;
                    const std::string n = to_lower(narrow(shown));
                    CoTaskMemFree(shown);
                    if (n.find(q) == std::string::npos || n.size() >= best_len || n.find("uninstall") != std::string::npos) continue;
                    if (FAILED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &id))) continue;
                    best = id;
                    best_len = n.size();
                    CoTaskMemFree(id);
                }
            }
        }
        CoUninitialize();
    }).join();
    return best;
}

bool open_store_app(const std::string& name) {
    const std::wstring id = store_app_id(name);
    return !id.empty() && shell_open(L"shell:AppsFolder\\" + id);
}

std::vector<HWND> matching_windows(const std::string& query) {
    std::string q = to_lower(query);
    std::vector<HWND> out;
    for (auto& w : list_top_windows()) {
        std::string p = to_lower(w.process);
        std::string base = p.size() > 4 && p.substr(p.size() - 4) == ".exe" ? p.substr(0, p.size() - 4) : p;
        if (to_lower(w.title).find(q) != std::string::npos || base == q) out.push_back(w.hwnd);
    }
    return out;
}

HWND target_window(const json& a) {
    std::string title = a.value("title", "");
    if (!title.empty()) return find_window(title).hwnd;
    HWND fg = GetForegroundWindow();
    return fg;
}

}  // namespace

void register_app_tools(Registry& r) {
    r.add({"open_app", "Launch an application by name (e.g. notepad, calculator, chrome, spotify, discord, steam).",
           schema_object({{"name", prop_string("Application name")}}, {"name"}), Tier::Safe,
           [](const json& a) -> std::string {
               std::string name = trim(a.value("name", ""));
               if (name.empty()) return "Error: no app name given";
               // Screenshots and recordings are built in; no capture program is started for them.
               for (const char* capture : {"screenshot", "screen shot", "screenshot tool", "screen capture", "screen recorder"})
                   if (to_lower(name) == capture) return "Error: use the screenshot or screen_record tool instead.";
               auto it = aliases().find(to_lower(name));
               if (it != aliases().end() && shell_open(it->second)) return "Opened " + name;
               if (open_from_start_menu(name)) return "Opened " + name;
               if (open_store_app(name)) return "Opened " + name;
               if (it == aliases().end() && shell_open(widen(name))) return "Opened " + name;  // exe on PATH / registered app path
               return "Could not find an app named '" + name + "'";
           },
           nullptr});

    r.add({"list_windows", "List the open application windows (title and program).", schema_object(json::object()), Tier::Safe,
           [](const json&) -> std::string {
               std::string out;
               int n = 0;
               for (auto& w : list_top_windows()) {
                   out += "- " + clip(w.title, 70) + " [" + w.process + "]\n";
                   if (++n >= 25) break;
               }
               return out.empty() ? "No windows found" : out;
           },
           nullptr});

    r.add({"focus_window", "Bring a window to the foreground by (part of) its title or program name.",
           schema_object({{"title", prop_string("Part of the window title or the program name, e.g. 'chrome'")}}, {"title"}), Tier::Safe,
           [](const json& a) -> std::string {
               auto w = find_window(a.value("title", ""));
               if (!w.hwnd) return "No window matching '" + a.value("title", "") + "'";
               force_foreground(w.hwnd);
               return "Focused: " + clip(w.title, 60);
           },
           nullptr});

    r.add({"window_action",
           "Minimize, maximize, restore or snap a window to the left/right half of the screen. Defaults to the active window.",
           schema_object({{"action", prop_enum("What to do", {"minimize", "maximize", "restore", "snap_left", "snap_right"})},
                          {"title", prop_string("Optional part of the window title; omit for the active window")}},
                         {"action"}),
           Tier::Safe,
           [](const json& a) -> std::string {
               HWND h = target_window(a);
               if (!h) return "No window found";
               std::string act = a.value("action", "");
               if (act == "minimize") ShowWindow(h, SW_MINIMIZE);
               else if (act == "maximize") ShowWindow(h, SW_MAXIMIZE);
               else if (act == "restore") ShowWindow(h, SW_RESTORE);
               else if (act == "snap_left" || act == "snap_right") {
                   MONITORINFO mi{sizeof(mi)};
                   GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
                   RECT w = mi.rcWork;
                   int half = (w.right - w.left) / 2;
                   ShowWindow(h, SW_RESTORE);
                   int x = act == "snap_left" ? w.left : w.left + half;
                   SetWindowPos(h, nullptr, x, w.top, half, w.bottom - w.top, SWP_NOZORDER | SWP_SHOWWINDOW);
               } else return "Unknown action '" + act + "'";
               return "Done: " + act + " " + clip(window_title(h), 50);
           },
           nullptr});

    r.add({"close_app", "Close an application's windows by title or program name (asks the app to close normally).",
           schema_object({{"name", prop_string("Window title fragment or program name, e.g. 'notepad'")}}, {"name"}), Tier::Moderate,
           [](const json& a) -> std::string {
               std::string name = trim(a.value("name", ""));
               if (name.empty()) {
                   HWND fg = GetForegroundWindow();
                   if (!fg) return "No active window";
                   PostMessageW(fg, WM_CLOSE, 0, 0);
                   return "Closed the active window";
               }
               auto ws = matching_windows(name);
               if (ws.empty()) return "No open window matches '" + name + "'";
               for (HWND h : ws) PostMessageW(h, WM_CLOSE, 0, 0);
               return "Asked " + std::to_string(ws.size()) + " window(s) of '" + name + "' to close";
           },
           nullptr});
}

}  // namespace vc::tools
