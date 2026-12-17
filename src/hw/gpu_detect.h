#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace vc {

enum class GpuVendor { Nvidia, Amd, Intel, Other };

struct GpuInfo {
    std::string name;
    unsigned vendor_id = 0;
    GpuVendor vendor = GpuVendor::Other;
    uint64_t vram_bytes = 0;
    bool software = false;
};

struct HardwareInfo {
    std::vector<GpuInfo> gpus;     // hardware adapters only, best first
    uint64_t ram_bytes = 0;
    bool cuda_driver_ok = false;   // nvcuda.dll loads and cuInit succeeds
    int cuda_driver_version = 0;   // e.g. 12040
    const GpuInfo* best() const { return gpus.empty() ? nullptr : &gpus.front(); }
    uint64_t best_vram() const { return gpus.empty() ? 0 : gpus.front().vram_bytes; }
};

HardwareInfo detect_hardware();
std::string describe_hardware(const HardwareInfo& hw);

}  // namespace vc
