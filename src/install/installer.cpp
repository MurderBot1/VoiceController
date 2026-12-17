#include "install/installer.h"

#include <windows.h>
#include <shlobj.h>

#include "tools/win_util.h"
#include "util.h"
#include "version.h"

namespace vc::install {
namespace fs = std::filesystem;

namespace {
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"VoiceController";
constexpr wchar_t kMutexName[] = L"Local\\VoiceController.SingleInstance";
}  // namespace

bool is_dev_build() { return std::string(VC_VERSION_STRING) == "0.0.0"; }

bool another_instance_running() {
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, kMutexName);
    if (!m) return false;
    CloseHandle(m);
    return true;
}

bool copy_self_to_install_dir(std::string* err) {
    fs::path dst = install_exe_path();
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    fs::path tmp = dst;
    tmp += L".copy";
    fs::copy_file(exe_path(), tmp, fs::copy_options::overwrite_existing, ec);
    if (ec) { if (err) *err = "could not copy the program: " + ec.message(); return false; }
    if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        if (err) *err = "could not replace the installed program (is it running?) error " + std::to_string(GetLastError());
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

bool create_start_menu_shortcut() {
    PWSTR programs = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &programs))) return false;
    fs::path lnk = fs::path(programs) / L"VoiceController.lnk";
    CoTaskMemFree(programs);
    bool co = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    bool ok = false;
    IShellLinkW* link = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
        link->SetPath(install_exe_path().c_str());
        link->SetWorkingDirectory(app_dir().c_str());
        link->SetDescription(L"Voice control for your PC");
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf)))) {
            ok = SUCCEEDED(pf->Save(lnk.c_str(), TRUE));
            pf->Release();
        }
        link->Release();
    }
    if (co) CoUninitialize();
    return ok;
}

bool set_autostart(bool on) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return false;
    bool ok;
    if (on) {
        std::wstring cmd = L"\"" + install_exe_path().wstring() + L"\" --autostart";
        ok = RegSetValueExW(k, kRunValue, 0, REG_SZ, (const BYTE*)cmd.c_str(), (DWORD)((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    } else {
        LONG r = RegDeleteValueW(k, kRunValue);
        ok = r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
    }
    RegCloseKey(k);
    return ok;
}

bool autostart_enabled() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return false;
    bool present = RegQueryValueExW(k, kRunValue, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    RegCloseKey(k);
    return present;
}

fs::path old_exe_path() {
    fs::path p = install_exe_path();
    p += L".old";
    return p;
}

void cleanup_old_exe() {
    std::error_code ec;
    fs::path p = old_exe_path();
    for (int i = 0; i < 25 && fs::exists(p, ec); ++i) {  // the previous process may still be exiting
        if (fs::remove(p, ec)) return;
        Sleep(200);
    }
}

std::string query_exe_version(const fs::path& exe) {
    auto r = tools::run_process_capture(L"\"" + exe.wstring() + L"\" --version", 5000, 200);
    if (!r.started) return {};
    auto pos = r.output.rfind(' ');
    return pos == std::string::npos ? std::string() : trim(r.output.substr(pos + 1));
}

}  // namespace vc::install
