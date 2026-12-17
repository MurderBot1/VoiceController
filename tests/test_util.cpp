#include "test.h"
#include "util.h"
#include "net/hash.h"
#include "hw/backend_select.h"

TEST(version_compare) {
    CHECK(vc::compare_versions("0.1.2", "0.1.10") < 0);
    CHECK(vc::compare_versions("v1.0.0", "1.0.0") == 0);
    CHECK(vc::compare_versions("2.0.0", "1.9.9") > 0);
    CHECK(vc::compare_versions("1.2", "1.2.0") == 0);
}

TEST(url_encode) { CHECK(vc::url_encode("a b&c") == "a%20b%26c"); }

TEST(sha256_known_vector) {
    CHECK(vc::sha256_bytes("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

static vc::HardwareInfo hw_with(unsigned vendor_id, bool cuda, int cuda_ver = 12040) {
    vc::HardwareInfo hw;
    vc::GpuInfo g;
    g.name = "Test GPU";
    g.vendor_id = vendor_id;
    g.vendor = vendor_id == 0x10DE ? vc::GpuVendor::Nvidia : vendor_id == 0x1002 ? vc::GpuVendor::Amd : vc::GpuVendor::Intel;
    g.vram_bytes = 8ull << 30;
    hw.gpus.push_back(g);
    hw.cuda_driver_ok = cuda;
    hw.cuda_driver_version = cuda_ver;
    return hw;
}

TEST(backend_plan_nvidia) {
    vc::Config cfg;
    auto plan = vc::plan_backends(hw_with(0x10DE, true), cfg);
    CHECK(plan.size() == 3 && plan[0] == vc::Backend::Cuda && plan[1] == vc::Backend::DirectML && plan[2] == vc::Backend::Cpu);
    // CUDA driver too old / absent -> skip CUDA
    plan = vc::plan_backends(hw_with(0x10DE, false), cfg);
    CHECK(plan[0] == vc::Backend::DirectML);
}

TEST(backend_plan_amd_and_cpu) {
    vc::Config cfg;
    auto plan = vc::plan_backends(hw_with(0x1002, false), cfg);
    CHECK(plan.size() == 2 && plan[0] == vc::Backend::DirectML && plan[1] == vc::Backend::Cpu);
    plan = vc::plan_backends(vc::HardwareInfo{}, cfg);
    CHECK(plan.size() == 1 && plan[0] == vc::Backend::Cpu);
}

TEST(backend_plan_failed_and_override) {
    vc::Config cfg;
    cfg.failed_backends = {"directml"};
    auto plan = vc::plan_backends(hw_with(0x1002, false), cfg);
    CHECK(plan.size() == 1 && plan[0] == vc::Backend::Cpu);
    cfg.failed_backends = {"cpu"};  // CPU is never dropped
    plan = vc::plan_backends(vc::HardwareInfo{}, cfg);
    CHECK(plan.size() == 1 && plan[0] == vc::Backend::Cpu);
    cfg.failed_backends.clear();
    cfg.backend_override = "cuda";
    plan = vc::plan_backends(hw_with(0x1002, false), cfg);
    CHECK(plan.size() == 2 && plan[0] == vc::Backend::Cuda && plan[1] == vc::Backend::Cpu);
}

TEST(bench_ordering) {
    vc::Config cfg;
    std::vector<vc::Backend> chain = {vc::Backend::DirectML, vc::Backend::Cpu};
    // no data: unchanged
    CHECK(vc::order_by_bench(chain, cfg) == chain);
    // GPU slower than CPU: CPU first and the slow GPU is dropped
    cfg.bench_ms = {{"directml", 203}, {"cpu", 84}};
    auto o = vc::order_by_bench(chain, cfg);
    CHECK(o.size() == 1 && o[0] == vc::Backend::Cpu);
    // GPU clearly faster: GPU first, CPU fallback
    cfg.bench_ms = {{"directml", 30}, {"cpu", 84}};
    o = vc::order_by_bench(chain, cfg);
    CHECK(o.size() == 2 && o[0] == vc::Backend::DirectML && o[1] == vc::Backend::Cpu);
    // only marginally faster (not < 80%): stay on CPU
    cfg.bench_ms = {{"directml", 80}, {"cpu", 84}};
    CHECK(vc::order_by_bench(chain, cfg)[0] == vc::Backend::Cpu);
    // manual override is never reordered
    cfg.backend_override = "directml";
    cfg.bench_ms = {{"directml", 500}, {"cpu", 84}};
    CHECK(vc::order_by_bench(chain, cfg) == chain);
}
