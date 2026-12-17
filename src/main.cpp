#include <windows.h>
#include <shellapi.h>

#include <string>

#include "app/app.h"
#include "cli.h"
#include "install/installer.h"
#include "util.h"
#include "version.h"

namespace {
constexpr wchar_t kMutexName[] = L"Local\\VoiceController.SingleInstance";

void launch(const std::filesystem::path& exe, const wchar_t* args) {
    std::wstring cmd = L"\"" + exe.wstring() + L"\" " + args;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
}

// Run once from anywhere (Downloads, Desktop...): install per-user, then start the installed copy.
int bootstrap() {
    if (vc::install::another_instance_running()) return 0;
    std::error_code ec;
    bool need_copy = true;
    if (std::filesystem::exists(vc::install_exe_path(), ec)) {
        std::string installed = vc::install::query_exe_version(vc::install_exe_path());
        if (!installed.empty() && vc::compare_versions(installed, VC_VERSION_STRING) >= 0) need_copy = false;
    }
    if (need_copy) {
        std::string err;
        if (!vc::install::copy_self_to_install_dir(&err)) {
            MessageBoxW(nullptr, vc::widen("VoiceController could not be installed:\n" + err).c_str(), L"VoiceController", MB_ICONERROR);
            return 1;
        }
    }
    vc::install::create_start_menu_shortcut();
    launch(vc::install_exe_path(), L"");
    return 0;
}
}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    int rc = vc::run_cli(argc, argv);
    if (rc >= 0) return rc;

    // A release exe launched from outside the install folder installs itself first. Dev builds run in place.
    if (!vc::install::is_dev_build() && !vc::running_from_install_dir()) return bootstrap();

    bool relaunch = false;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--restarted" || a == L"--post-update") relaunch = true;
    }

    // Single instance. After a self-restart/update the previous process may still be exiting: retry briefly.
    HANDLE mutex = nullptr;
    for (int attempt = 0; attempt < 50; ++attempt) {
        mutex = CreateMutexW(nullptr, TRUE, kMutexName);
        if (GetLastError() != ERROR_ALREADY_EXISTS) break;
        CloseHandle(mutex);
        mutex = nullptr;
        if (!relaunch) return 0;
        Sleep(200);
    }
    if (!mutex) return 0;

    vc::App app;
    rc = app.run(inst);
    CloseHandle(mutex);
    return rc;
}
