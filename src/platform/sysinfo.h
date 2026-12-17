#pragma once
#include <cstdint>
#include <string>

namespace vc::platform {

struct SystemInfo {
    std::string os;         // "windows" | "macos" | "linux"
    std::string arch;       // "x86_64" | "arm64" | "unknown"
    unsigned cpu_count = 0;
    uint64_t ram_bytes = 0;  // 0 when unknown
};

SystemInfo system_info();

}  // namespace vc::platform
