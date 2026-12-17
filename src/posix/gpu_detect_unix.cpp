// Hardware detection for macOS/Linux (Windows uses src/hw/gpu_detect.cpp).
//  Linux: NVIDIA via nvidia-smi / /proc/driver/nvidia and libcuda.so.1 (dlopen), AMD/Intel via /sys/class/drm,
//         RAM from /proc/meminfo.
//  macOS: Apple Silicon (unified memory) vs Intel via sysctl; Apple Silicon is reported as an "Apple ..." adapter
//         with vendor Other so plan_backends() picks CoreML.
#include "hw/gpu_detect.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "platform/process.h"
#include "util.h"

#ifdef __APPLE__
#include <sys/sysctl.h>
#include <sys/types.h>
#else
#include <dlfcn.h>
#endif

namespace vc {
namespace {
namespace fs = std::filesystem;

std::string trim_ws(std::string s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

#ifndef __APPLE__
std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return s;
}

void probe_cuda_linux(HardwareInfo& hw) {
    void* m = dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!m) return;
    using CuInit = int (*)(unsigned);
    using CuVer = int (*)(int*);
    auto init = reinterpret_cast<CuInit>(dlsym(m, "cuInit"));
    auto ver = reinterpret_cast<CuVer>(dlsym(m, "cuDriverGetVersion"));
    if (init && init(0) == 0) {
        hw.cuda_driver_ok = true;
        int v = 0;
        if (ver && ver(&v) == 0) hw.cuda_driver_version = v;
    }
    dlclose(m);
}

void detect_nvidia_linux(HardwareInfo& hw) {
    platform::ProcessOptions opt;
    opt.timeout_ms = 3000;
    opt.max_output = 8192;
    auto r = platform::run_process(
        {"nvidia-smi", "--query-gpu=name,memory.total", "--format=csv,noheader,nounits"}, opt);
    if (r.started && r.exit_code == 0) {
        size_t pos = 0;
        while (pos < r.output.size()) {
            size_t nl = r.output.find('\n', pos);
            std::string line = trim_ws(r.output.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos));
            pos = nl == std::string::npos ? r.output.size() : nl + 1;
            if (line.empty()) continue;
            GpuInfo g;
            g.vendor = GpuVendor::Nvidia;
            g.vendor_id = 0x10DE;
            size_t comma = line.rfind(',');
            if (comma != std::string::npos) {
                g.name = trim_ws(line.substr(0, comma));
                unsigned long long mb = std::strtoull(line.c_str() + comma + 1, nullptr, 10);
                g.vram_bytes = mb * 1024ull * 1024ull;
            } else {
                g.name = line;
            }
            if (!g.name.empty()) hw.gpus.push_back(g);
        }
    }
    bool has_nvidia = std::any_of(hw.gpus.begin(), hw.gpus.end(),
                                  [](const GpuInfo& g) { return g.vendor == GpuVendor::Nvidia; });
    const bool proc_present = fs::exists("/proc/driver/nvidia/version");
    if (!has_nvidia && proc_present) {
        GpuInfo g;
        g.name = "NVIDIA GPU";
        g.vendor = GpuVendor::Nvidia;
        g.vendor_id = 0x10DE;
        std::error_code ec;
        for (auto& e : fs::directory_iterator("/proc/driver/nvidia/gpus", ec)) {
            std::string info = read_file(e.path() / "information");
            size_t p = info.find("Model:");
            if (p != std::string::npos) {
                size_t end = info.find('\n', p);
                std::string model = trim_ws(info.substr(p + 6, end == std::string::npos ? std::string::npos : end - p - 6));
                if (!model.empty()) {
                    g.name = model;
                    break;
                }
            }
        }
        hw.gpus.push_back(g);
    }
    if (has_nvidia || proc_present) probe_cuda_linux(hw);
}

bool is_card_name(const std::string& n) {
    if (n.size() < 5 || n.compare(0, 4, "card") != 0) return false;
    for (size_t i = 4; i < n.size(); ++i)
        if (n[i] < '0' || n[i] > '9') return false;
    return true;
}

void detect_drm_linux(HardwareInfo& hw) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator("/sys/class/drm", ec)) {
        std::string card = e.path().filename().string();
        if (!is_card_name(card)) continue;
        fs::path dev = e.path() / "device";
        std::string v = trim_ws(read_file(dev / "vendor"));
        unsigned vid = (unsigned)std::strtoul(v.c_str(), nullptr, 0);
        if (vid == 0 || vid == 0x10DE) continue;  // NVIDIA is handled above; 0 = virtual / no PCI device
        GpuVendor vendor;
        if (vid == 0x1002 || vid == 0x1022) vendor = GpuVendor::Amd;
        else if (vid == 0x8086) vendor = GpuVendor::Intel;
        else continue;
        GpuInfo g;
        g.vendor = vendor;
        g.vendor_id = vid;
        std::string label = trim_ws(read_file(dev / "product_name"));
        if (label.empty()) label = trim_ws(read_file(dev / "label"));
        g.name = !label.empty() ? label : (vendor == GpuVendor::Amd ? "AMD GPU" : "Intel GPU");
        std::string vram = trim_ws(read_file(dev / "mem_info_vram_total"));
        if (!vram.empty()) g.vram_bytes = std::strtoull(vram.c_str(), nullptr, 10);
        hw.gpus.push_back(g);
    }
}

uint64_t ram_linux() {
    std::ifstream f("/proc/meminfo");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("MemTotal:", 0) == 0) {
            unsigned long long kb = std::strtoull(line.c_str() + 9, nullptr, 10);
            return kb * 1024ull;
        }
    }
    return 0;
}
#else
uint64_t sysctl_u64(const char* name) {
    uint64_t v = 0;
    size_t n = sizeof(v);
    return sysctlbyname(name, &v, &n, nullptr, 0) == 0 ? v : 0;
}

std::string sysctl_str(const char* name) {
    char buf[512];
    size_t n = sizeof(buf);
    if (sysctlbyname(name, buf, &n, nullptr, 0) != 0) return {};
    size_t len = 0;
    while (len < n && buf[len] != '\0') ++len;
    return std::string(buf, len);
}
#endif

}  // namespace

HardwareInfo detect_hardware() {
    HardwareInfo hw;
#ifdef __APPLE__
    hw.ram_bytes = sysctl_u64("hw.memsize");
    std::string brand = sysctl_str("machdep.cpu.brand_string");
    std::string model = sysctl_str("hw.model");
    bool apple_silicon = false;
#if defined(__arm64__) || defined(__aarch64__)
    apple_silicon = true;
#endif
    if (brand.rfind("Apple", 0) == 0) apple_silicon = true;
    if (apple_silicon) {
        GpuInfo g;
        g.name = brand.empty() ? std::string("Apple Silicon") : brand;
        g.vendor_id = 0x106B;  // Apple
        g.vendor = GpuVendor::Other;  // unified memory; plan_backends() picks CoreML from the "Apple" name
        g.vram_bytes = hw.ram_bytes;
        hw.gpus.push_back(g);
    } else if (!brand.empty() || !model.empty()) {
        // Intel Mac: no supported GPU inference backend; vendor Other keeps plan_backends() on CPU.
        GpuInfo g;
        g.name = !brand.empty() ? brand : model;
        g.vendor = GpuVendor::Other;
        g.vram_bytes = 0;
        hw.gpus.push_back(g);
    }
#else
    hw.ram_bytes = ram_linux();
    detect_nvidia_linux(hw);
    detect_drm_linux(hw);
    std::stable_sort(hw.gpus.begin(), hw.gpus.end(),
                     [](const GpuInfo& a, const GpuInfo& b) { return a.vram_bytes > b.vram_bytes; });
#endif
    return hw;
}

std::string describe_hardware(const HardwareInfo& hw) {
    std::string s = "RAM " + std::to_string(hw.ram_bytes >> 30) + " GB";
    if (hw.gpus.empty()) return s + ", no GPU";
    for (auto& g : hw.gpus)
        s += "; GPU: " + g.name + " (" + std::to_string(g.vram_bytes >> 20) + " MB, vendor " +
             std::to_string(g.vendor_id) + ")";
    if (hw.cuda_driver_ok) s += "; CUDA driver " + std::to_string(hw.cuda_driver_version);
    return s;
}

}  // namespace vc
