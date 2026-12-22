#include "platform/running_apps.h"

#include "util.h"

#if defined(_WIN32)
#include <tlhelp32.h>
#elif defined(__APPLE__)
#include <libproc.h>
#include <vector>
#else
#include <filesystem>
#include <fstream>
#endif

namespace vc::platform {
namespace {
void add(std::set<std::string>& out, std::string n) {
    for (auto& c : n)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (n.size() > 4 && n.compare(n.size() - 4, 4, ".exe") == 0) n.resize(n.size() - 4);
    if (!n.empty()) out.insert(std::move(n));
}
}  // namespace

std::set<std::string> running_apps() {
    std::set<std::string> out;
#if defined(_WIN32)
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) add(out, narrow(pe.szExeFile));
    CloseHandle(snap);
#elif defined(__APPLE__)
    std::vector<pid_t> pids(8192);
    int bytes = proc_listallpids(pids.data(), (int)(pids.size() * sizeof(pid_t)));
    for (int i = 0; i < bytes && i < (int)pids.size(); ++i) {
        char name[256] = {};
        if (proc_name(pids[i], name, sizeof(name)) > 0) add(out, name);
    }
#else
    std::error_code ec;
    for (std::filesystem::directory_iterator it("/proc", ec), end; !ec && it != end; it.increment(ec)) {
        std::ifstream f(it->path() / "comm");
        std::string n;
        if (f && std::getline(f, n)) add(out, n);
    }
#endif
    return out;
}

}  // namespace vc::platform
