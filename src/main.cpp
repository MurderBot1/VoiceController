#include <windows.h>
#include <shellapi.h>

#include <string>

#include "app/app.h"
#include "cli.h"
#include "util.h"

namespace {
constexpr wchar_t kMutexName[] = L"Local\\VoiceController.SingleInstance";
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    int rc = vc::run_cli(argc, argv);
    if (rc >= 0) return rc;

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
