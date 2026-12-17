#include "hw/backend_select.h"

#include <algorithm>

namespace vc {
namespace {
// Unified-memory Apple Silicon GPUs are reported by gpu_detect_unix.cpp as an "Apple ..." adapter with vendor Other.
bool is_apple_silicon(const GpuInfo& g) {
    return g.vendor == GpuVendor::Other && g.name.rfind("Apple", 0) == 0;
}
}  // namespace

const char* backend_name(Backend b) {
    switch (b) {
    case Backend::Cuda: return "cuda";
    case Backend::DirectML: return "directml";
    case Backend::CoreML: return "coreml";
    default: return "cpu";
    }
}
const char* backend_provider(Backend b) { return backend_name(b); }

std::string backend_label(Backend b) {
    switch (b) {
    case Backend::Cuda: return "CUDA (NVIDIA)";
    case Backend::DirectML: return "DirectML (AMD/Intel GPU)";
    case Backend::CoreML: return "CoreML (Apple Silicon)";
    default: return "CPU";
    }
}

bool backend_from_name(const std::string& s, Backend* out) {
    if (s == "cuda") { *out = Backend::Cuda; return true; }
    if (s == "directml") { *out = Backend::DirectML; return true; }
    if (s == "coreml") { *out = Backend::CoreML; return true; }
    if (s == "cpu") { *out = Backend::Cpu; return true; }
    return false;
}

std::vector<Backend> plan_backends(const HardwareInfo& hw, const Config& cfg) {
    std::vector<Backend> chain;
    Backend forced;
    if (cfg.backend_override != "auto" && backend_from_name(cfg.backend_override, &forced)) {
        chain.push_back(forced);
    } else if (const GpuInfo* g = hw.best()) {
        if (is_apple_silicon(*g)) {
            chain.push_back(Backend::CoreML);
        } else switch (g->vendor) {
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

std::vector<Backend> order_by_bench(const std::vector<Backend>& chain, const Config& cfg) {
    if (cfg.backend_override != "auto") return chain;
    auto ms = [&](Backend b, double* out) {
        auto it = cfg.bench_ms.find(backend_name(b));
        if (it == cfg.bench_ms.end() || it->second <= 0) return false;
        *out = it->second;
        return true;
    };
    double cpu_ms = 0;
    if (!ms(Backend::Cpu, &cpu_ms)) return chain;  // nothing to compare against
    std::vector<Backend> fast, rest;
    for (Backend b : chain) {
        if (b == Backend::Cpu) continue;
        double t = 0;
        if (ms(b, &t) && t < cpu_ms * 0.8) fast.push_back(b);   // measured and clearly faster
        else if (!ms(b, &t)) rest.push_back(b);                  // unmeasured: leave it after CPU as a fallback
    }
    std::vector<Backend> out = fast;
    out.push_back(Backend::Cpu);
    // Slower GPUs are deliberately dropped from the chain in auto mode; unmeasured ones stay as fallbacks.
    out.insert(out.end(), rest.begin(), rest.end());
    return out;
}

}  // namespace vc
