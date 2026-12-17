#include <windows.h>

#include "app/app.h"
#include "util.h"

namespace {
constexpr wchar_t kMutexName[] = L"Local\\VoiceController.SingleInstance";
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;  // already running

    vc::App app;
    int rc = app.run(inst);
    CloseHandle(mutex);
    return rc;
}
