#include "hw/gpu_detect.h"

#include <windows.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>

#include "util.h"

using Microsoft::WRL::ComPtr;

namespace vc {
namespace {

GpuVendor vendor_from_id(unsigned id) {
    switch (id) {
    case 0x10DE: return GpuVendor::Nvidia;
    case 0x1002: case 0x1022: return GpuVendor::Amd;
    case 0x8086: return GpuVendor::Intel;
    default: return GpuVendor::Other;
    }
}

void probe_cuda(HardwareInfo& hw) {
    HMODULE m = LoadLibraryExW(L"nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m) return;
    using CuInit = int(__stdcall*)(unsigned);
    using CuVer = int(__stdcall*)(int*);
    auto init = (CuInit)GetProcAddress(m, "cuInit");
    auto ver = (CuVer)GetProcAddress(m, "cuDriverGetVersion");
    if (init && init(0) == 0) {
        hw.cuda_driver_ok = true;
        int v = 0;
        if (ver && ver(&v) == 0) hw.cuda_driver_version = v;
    }
    FreeLibrary(m);
}

}  // namespace

HardwareInfo detect_hardware() {
    HardwareInfo hw;
    MEMORYSTATUSEX ms{sizeof(ms)};
    if (GlobalMemoryStatusEx(&ms)) hw.ram_bytes = ms.ullTotalPhys;

    ComPtr<IDXGIFactory1> f1;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&f1)))) {
        ComPtr<IDXGIFactory6> f6;
        f1.As(&f6);
        for (UINT i = 0;; ++i) {
            ComPtr<IDXGIAdapter1> a;
            HRESULT hr = f6 ? f6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&a))
                            : f1->EnumAdapters1(i, &a);
            if (FAILED(hr)) break;
            DXGI_ADAPTER_DESC1 d{};
            a->GetDesc1(&d);
            GpuInfo g;
            g.name = narrow(d.Description);
            g.vendor_id = d.VendorId;
            g.vendor = vendor_from_id(d.VendorId);
            g.vram_bytes = d.DedicatedVideoMemory;
            g.software = (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || d.VendorId == 0x1414;  // Microsoft Basic Render
            if (!g.software) hw.gpus.push_back(g);
        }
        // Prefer the adapter with the most dedicated VRAM (discrete over integrated).
        std::stable_sort(hw.gpus.begin(), hw.gpus.end(),
                         [](const GpuInfo& a, const GpuInfo& b) { return a.vram_bytes > b.vram_bytes; });
    }
    if (std::any_of(hw.gpus.begin(), hw.gpus.end(), [](const GpuInfo& g) { return g.vendor == GpuVendor::Nvidia; }))
        probe_cuda(hw);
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
