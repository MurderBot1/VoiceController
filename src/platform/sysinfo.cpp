#include "platform/sysinfo.h"

#include <thread>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/types.h>
#else
#include <fstream>
#include <sstream>
#endif

namespace vc::platform {

SystemInfo system_info() {
    SystemInfo s;
    s.cpu_count = std::thread::hardware_concurrency();
#if defined(_M_X64) || defined(__x86_64__)
    s.arch = "x86_64";
#elif defined(_M_ARM64) || defined(__aarch64__)
    s.arch = "arm64";
#else
    s.arch = "unknown";
#endif
#ifdef _WIN32
    s.os = "windows";
    MEMORYSTATUSEX ms{sizeof(ms)};
    if (GlobalMemoryStatusEx(&ms)) s.ram_bytes = ms.ullTotalPhys;
#elif defined(__APPLE__)
    s.os = "macos";
    uint64_t mem = 0;
    size_t len = sizeof(mem);
    if (sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0) s.ram_bytes = mem;
#else
    s.os = "linux";
    std::ifstream f("/proc/meminfo");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("MemTotal:", 0) == 0) {
            std::istringstream ss(line.substr(9));
            unsigned long long kb = 0;
            ss >> kb;
            s.ram_bytes = kb * 1024ull;
            break;
        }
    }
#endif
    return s;
}

}  // namespace vc::platform
