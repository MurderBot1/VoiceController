// macOS/Linux only: headless tests for the runtime pack selection/verification helpers, the provisioning layout
// (markers + library names), CoreML backend planning/bench ordering and hardware description. No test downloads
// anything or touches the real user data directory.
#ifndef _WIN32

#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "hw/backend_select.h"
#include "hw/gpu_detect.h"
#include "install/provision.h"
#include "test.h"
#include "util.h"

using namespace vc;
namespace fs = std::filesystem;

namespace {

using provision::pack_complete;
using provision::select_pack_asset;
using provision::select_pack_url;

// Point app_dir() at a scratch folder before anything calls it (it is cached on first use).
struct DataDirSandbox {
    DataDirSandbox() {
        auto d = fs::temp_directory_path() / ("vc_test_provision_" + std::to_string((long)getpid()));
        std::error_code ec;
        fs::remove_all(d, ec);
        fs::create_directories(d, ec);
        setenv("VC_DATA_DIR", d.string().c_str(), 1);
    }
} g_sandbox;

GpuInfo make_gpu(const char* name, GpuVendor vendor, unsigned vendor_id, uint64_t vram) {
    GpuInfo g;
    g.name = name;
    g.vendor = vendor;
    g.vendor_id = vendor_id;
    g.vram_bytes = vram;
    return g;
}

void touch(const fs::path& p) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    write_text_file(p, "x");
}

std::string asset(const char* suffix) { return "sherpa-onnx-v2.0.4-" + std::string(suffix); }

std::string host_lib_api() {
#ifdef __APPLE__
    return "libsherpa-onnx-c-api.dylib";
#else
    return "libsherpa-onnx-c-api.so";
#endif
}

std::string host_lib_ort() {
#ifdef __APPLE__
    return "libonnxruntime.dylib";
#else
    return "libonnxruntime.so";
#endif
}

}  // namespace

TEST(unix_pack_asset_cpu_and_gpu) {
    CHECK(select_pack_asset(Backend::Cpu, "osx", "arm64") == asset("osx-arm64-shared-lib.tar.bz2"));
    CHECK(select_pack_asset(Backend::Cpu, "osx", "x64") == asset("osx-x64-shared-lib.tar.bz2"));
    CHECK(select_pack_asset(Backend::Cpu, "linux", "x64") == asset("linux-x64-shared-lib.tar.bz2"));
    CHECK(select_pack_asset(Backend::Cpu, "linux", "x86_64") == asset("linux-x64-shared-lib.tar.bz2"));
    CHECK(select_pack_asset(Backend::Cpu, "linux", "aarch64") == asset("linux-aarch64-shared-cpu-lib.tar.bz2"));
    CHECK(select_pack_asset(Backend::Cpu, "osx", "aarch64") == asset("osx-arm64-shared-lib.tar.bz2"));
    // Inputs are matched case-insensitively.
    CHECK(select_pack_asset(Backend::Cpu, "Linux", "X64") == asset("linux-x64-shared-lib.tar.bz2"));
    // Unsupported platform/arch combinations select nothing.
    CHECK(select_pack_asset(Backend::Cpu, "linux", "armv7").empty());
    CHECK(select_pack_asset(Backend::Cpu, "windows", "x64").empty());

    // DirectML is Windows-only; CUDA only exists for Linux x64 in v2.0.4.
    CHECK(select_pack_asset(Backend::DirectML, "osx", "arm64").empty());
    CHECK(select_pack_asset(Backend::DirectML, "linux", "x64").empty());
    std::string cuda = select_pack_asset(Backend::Cuda, "linux", "x64");
    CHECK(cuda.rfind("sherpa-onnx-v2.0.4-cuda-", 0) == 0);
    CHECK(cuda.find("linux-x64-gpu") != std::string::npos);
    CHECK(cuda.size() > 4 && cuda.compare(cuda.size() - 8, 8, ".tar.bz2") == 0);
    CHECK(select_pack_asset(Backend::Cuda, "linux", "aarch64").empty());
    CHECK(select_pack_asset(Backend::Cuda, "osx", "arm64").empty());
    CHECK(select_pack_asset(Backend::Cuda, "osx", "x64").empty());
}

TEST(unix_pack_asset_coreml_shares_macos_pack) {
    // The macOS shared-lib pack's onnxruntime already includes the CoreML execution provider.
    CHECK(select_pack_asset(Backend::CoreML, "osx", "arm64") == select_pack_asset(Backend::Cpu, "osx", "arm64"));
    CHECK(select_pack_asset(Backend::CoreML, "osx", "arm64") == asset("osx-arm64-shared-lib.tar.bz2"));
    CHECK(select_pack_asset(Backend::CoreML, "osx", "x64") == select_pack_asset(Backend::Cpu, "osx", "x64"));
    CHECK(select_pack_asset(Backend::CoreML, "linux", "x64").empty());
    CHECK(select_pack_asset(Backend::CoreML, "linux", "aarch64").empty());
}

TEST(unix_pack_url) {
    std::string a = select_pack_asset(Backend::Cpu, "linux", "x64");
    CHECK(select_pack_url(Backend::Cpu, "linux", "x64") ==
          "https://github.com/k2-fsa/sherpa-onnx/releases/download/v2.0.4/" + a);
    CHECK(select_pack_url(Backend::CoreML, "osx", "arm64") ==
          "https://github.com/k2-fsa/sherpa-onnx/releases/download/v2.0.4/" + asset("osx-arm64-shared-lib.tar.bz2"));
    CHECK(select_pack_url(Backend::Cuda, "osx", "arm64").empty());
    CHECK(select_pack_url(Backend::DirectML, "linux", "x64").empty());
}

TEST(unix_pack_complete_checks_marker_and_libs) {
    auto dir = fs::temp_directory_path() / ("vc_test_pack_" + std::to_string((long)getpid()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    // Empty directory: incomplete on every OS.
    CHECK(!pack_complete(dir, "linux"));
    CHECK(!pack_complete(dir, "osx"));
    CHECK(!pack_complete(dir / "missing", "linux"));

    // Libs without the marker are not enough.
    touch(dir / "libsherpa-onnx-c-api.so");
    touch(dir / "libonnxruntime.so");
    CHECK(!pack_complete(dir, "linux"));

    // Marker + both libs complete the Linux pack, but not the macOS one (.dylib names required).
    touch(dir / ".installed");
    CHECK(pack_complete(dir, "linux"));
    CHECK(!pack_complete(dir, "osx"));

    // Adding the dylibs completes a macOS pack too; removing one required lib breaks it again.
    touch(dir / "libsherpa-onnx-c-api.dylib");
    touch(dir / "libonnxruntime.dylib");
    CHECK(pack_complete(dir, "osx"));
    fs::remove(dir / "libonnxruntime.so", ec);
    CHECK(!pack_complete(dir, "linux"));
    CHECK(pack_complete(dir, "osx"));

    fs::remove_all(dir, ec);
}

TEST(unix_provision_paths_and_markers) {
    std::error_code ec;
    // Fresh sandbox: nothing is installed yet.
    fs::remove_all(app_dir() / "packs", ec);
    fs::remove_all(app_dir() / "models", ec);
    CHECK(!provision::pack_installed(Backend::Cpu));
    CHECK(!provision::stt_installed());
    CHECK(!provision::tts_installed());

    CHECK(provision::pack_dir(Backend::Cpu) == app_dir() / "packs" / "cpu");
    CHECK(provision::pack_dir(Backend::Cuda) == app_dir() / "packs" / "cuda");
    CHECK(provision::pack_dir(Backend::DirectML) == app_dir() / "packs" / "directml");
#ifdef __APPLE__
    CHECK(provision::pack_dir(Backend::CoreML) == app_dir() / "packs" / "cpu");
#endif
    CHECK(provision::stt_dir() == app_dir() / "models" / "parakeet-tdt-0.6b-v3-int8");
    CHECK(provision::tts_dir() == app_dir() / "models" / "kokoro-int8-multi-lang-v1_0");

    // A pack directory with the marker and libraries for this OS counts as installed; another backend does not.
    touch(provision::pack_dir(Backend::Cpu) / ".installed");
    touch(provision::pack_dir(Backend::Cpu) / host_lib_api());
    CHECK(!provision::pack_installed(Backend::Cpu));  // onnxruntime lib still missing
    touch(provision::pack_dir(Backend::Cpu) / host_lib_ort());
    CHECK(provision::pack_installed(Backend::Cpu));
    CHECK(!provision::pack_installed(Backend::Cuda));

    // STT needs the marker and all four model files.
    touch(provision::stt_dir() / ".installed");
    touch(provision::stt_dir() / "encoder.int8.onnx");
    touch(provision::stt_dir() / "decoder.int8.onnx");
    touch(provision::stt_dir() / "joiner.int8.onnx");
    CHECK(!provision::stt_installed());  // tokens.txt missing
    touch(provision::stt_dir() / "tokens.txt");
    CHECK(provision::stt_installed());

    // TTS needs the marker, model, voices and tokens.
    touch(provision::tts_dir() / ".installed");
    touch(provision::tts_dir() / "model.int8.onnx");
    touch(provision::tts_dir() / "voices.bin");
    CHECK(!provision::tts_installed());
    touch(provision::tts_dir() / "tokens.txt");
    CHECK(provision::tts_installed());

    // Removing the marker uninstalls.
    fs::remove(provision::tts_dir() / ".installed", ec);
    CHECK(!provision::tts_installed());

    fs::remove_all(app_dir() / "packs", ec);
    fs::remove_all(app_dir() / "models", ec);
}

TEST(unix_backend_names_include_coreml) {
    CHECK(std::string(backend_name(Backend::CoreML)) == "coreml");
    CHECK(std::string(backend_provider(Backend::CoreML)) == "coreml");
    CHECK(backend_label(Backend::CoreML).find("CoreML") != std::string::npos);
    Backend b = Backend::Cpu;
    CHECK(backend_from_name("coreml", &b) && b == Backend::CoreML);
    CHECK(backend_from_name("cuda", &b) && b == Backend::Cuda);
    CHECK(backend_from_name("directml", &b) && b == Backend::DirectML);
    CHECK(backend_from_name("cpu", &b) && b == Backend::Cpu);
    CHECK(!backend_from_name("CoreML", &b));
    CHECK(!backend_from_name("metal", &b));
}

TEST(unix_plan_backends_apple_silicon_uses_coreml) {
    // Apple Silicon: unified-memory "Apple ..." adapter with vendor Other (as reported by gpu_detect_unix.cpp).
    HardwareInfo apple;
    apple.ram_bytes = 16ull << 30;
    apple.gpus.push_back(make_gpu("Apple M3", GpuVendor::Other, 0x106B, apple.ram_bytes));
    Config cfg;
    std::vector<Backend> chain = plan_backends(apple, cfg);
    CHECK(chain.size() == 2 && chain[0] == Backend::CoreML && chain[1] == Backend::Cpu);

    // Once CoreML failed, only CPU remains.
    cfg.failed_backends = {"coreml"};
    chain = plan_backends(apple, cfg);
    CHECK(chain.size() == 1 && chain[0] == Backend::Cpu);

    // Explicit override wins; CoreML can also be forced.
    cfg = Config{};
    cfg.backend_override = "coreml";
    chain = plan_backends(apple, cfg);
    CHECK(chain.size() == 2 && chain[0] == Backend::CoreML && chain[1] == Backend::Cpu);
    cfg.backend_override = "cpu";
    chain = plan_backends(apple, cfg);
    CHECK(chain.size() == 1 && chain[0] == Backend::Cpu);

    // Intel Mac (brand string does not start with "Apple"): no GPU backend, CPU only.
    HardwareInfo intel;
    intel.ram_bytes = 16ull << 30;
    intel.gpus.push_back(make_gpu("Intel(R) Core(TM) i7-9750H CPU @ 2.60GHz", GpuVendor::Other, 0, 0));
    chain = plan_backends(intel, Config{});
    CHECK(chain.size() == 1 && chain[0] == Backend::Cpu);

    // Windows-style NVIDIA hardware is unaffected by the CoreML branch.
    HardwareInfo nv;
    nv.ram_bytes = 32ull << 30;
    nv.cuda_driver_ok = true;
    nv.cuda_driver_version = 12050;
    nv.gpus.push_back(make_gpu("NVIDIA GeForce RTX 4070", GpuVendor::Nvidia, 0x10DE, 12ull << 30));
    chain = plan_backends(nv, Config{});
    CHECK(chain.size() == 3 && chain[0] == Backend::Cuda && chain[1] == Backend::DirectML && chain[2] == Backend::Cpu);
}

TEST(unix_order_by_bench_coreml) {
    std::vector<Backend> chain = {Backend::CoreML, Backend::Cpu};
    Config cfg;
    cfg.bench_ms["coreml"] = 120;
    cfg.bench_ms["cpu"] = 800;  // CoreML is clearly faster (< 80% of CPU)
    auto out = order_by_bench(chain, cfg);
    CHECK(out.size() == 2 && out[0] == Backend::CoreML && out[1] == Backend::Cpu);

    cfg.bench_ms["coreml"] = 700;  // slower than 0.8 * 800: dropped in auto mode
    out = order_by_bench(chain, cfg);
    CHECK(out.size() == 1 && out[0] == Backend::Cpu);

    cfg.bench_ms.erase("coreml");  // unmeasured: stays after CPU as a fallback
    out = order_by_bench(chain, cfg);
    CHECK(out.size() == 2 && out[0] == Backend::Cpu && out[1] == Backend::CoreML);

    cfg.bench_ms["coreml"] = 50;
    cfg.backend_override = "coreml";  // overridden: chain order is kept
    out = order_by_bench(chain, cfg);
    CHECK(out.size() == 2 && out[0] == Backend::CoreML && out[1] == Backend::Cpu);
}

TEST(unix_describe_hardware_and_detect) {
    HardwareInfo empty;
    empty.ram_bytes = 16ull << 30;
    CHECK(describe_hardware(empty) == "RAM 16 GB, no GPU");

    HardwareInfo apple;
    apple.ram_bytes = 16ull << 30;
    apple.gpus.push_back(make_gpu("Apple M3", GpuVendor::Other, 0x106B, 8ull << 30));
    std::string d = describe_hardware(apple);
    CHECK(d.find("RAM 16 GB") != std::string::npos);
    CHECK(d.find("Apple M3") != std::string::npos);
    CHECK(d.find("8192 MB") != std::string::npos);

    apple.cuda_driver_ok = true;
    apple.cuda_driver_version = 12040;
    CHECK(describe_hardware(apple).find("CUDA driver 12040") != std::string::npos);

    // Real detection must at least find RAM and produce a non-empty description on Linux and macOS.
    HardwareInfo hw = detect_hardware();
    CHECK(hw.ram_bytes > 0);
    CHECK(!describe_hardware(hw).empty());
#ifdef __APPLE__
    // Every Mac has either an Apple Silicon or Intel entry in the GPU list, and Apple Silicon reports CoreML.
    CHECK(!hw.gpus.empty());
    bool apple_cpu = hw.gpus[0].name.rfind("Apple", 0) == 0;
    if (apple_cpu) {
        CHECK(hw.gpus[0].vendor == GpuVendor::Other);
        auto chain = plan_backends(hw, Config{});
        CHECK(chain.size() == 2 && chain[0] == Backend::CoreML);
    }
#endif
}

#endif  // _WIN32
