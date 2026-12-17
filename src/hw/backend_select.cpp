#include "hw/backend_select.h"

#include <algorithm>

namespace vc {

const char* backend_name(Backend b) {
    switch (b) {
    case Backend::Cuda: return "cuda";
    case Backend::DirectML: return "directml";
    default: return "cpu";
    }
}
const char* backend_provider(Backend b) { return backend_name(b); }

std::string backend_label(Backend b) {
    switch (b) {
    case Backend::Cuda: return "CUDA (NVIDIA)";
    case Backend::DirectML: return "DirectML (AMD/Intel GPU)";
    default: return "CPU";
    }
}

bool backend_from_name(const std::string& s, Backend* out) {
    if (s == "cuda") { *out = Backend::Cuda; return true; }
    if (s == "directml") { *out = Backend::DirectML; return true; }
    if (s == "cpu") { *out = Backend::Cpu; return true; }
    return false;
}

std::vector<Backend> plan_backends(const HardwareInfo& hw, const Config& cfg) {
    std::vector<Backend> chain;
    Backend forced;
    if (cfg.backend_override != "auto" && backend_from_name(cfg.backend_override, &forced)) {
        chain.push_back(forced);
    } else if (const GpuInfo* g = hw.best()) {
        switch (g->vendor) {
        case GpuVendor::Nvidia:
            if (hw.cuda_driver_ok && hw.cuda_driver_version >= 12000) chain.push_back(Backend::Cuda);
            chain.push_back(Backend::DirectML);
            break;
        case GpuVendor::Amd:
        case GpuVendor::Intel:
            chain.push_back(Backend::DirectML);
            break;
        default: break;
        }
    }
    chain.push_back(Backend::Cpu);

    std::vector<Backend> out;
    for (Backend b : chain) {
        bool failed = std::find(cfg.failed_backends.begin(), cfg.failed_backends.end(), backend_name(b)) != cfg.failed_backends.end();
        bool dup = std::find(out.begin(), out.end(), b) != out.end();
        if ((!failed || b == Backend::Cpu) && !dup) out.push_back(b);
    }
    return out;
}

}  // namespace vc
