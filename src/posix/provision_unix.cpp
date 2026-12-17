// macOS/Linux provisioning: downloads the sherpa-onnx runtime pack for this OS/arch and the STT/TTS models
// (Windows uses src/install/provision.cpp). Same markers, model URLs and directory layout as Windows, so a data
// directory copied between platforms keeps its models. Archives are extracted with the system `tar`.
#include "install/provision.h"

#include <atomic>
#include <fstream>
#include <nlohmann/json.hpp>

#include "net/hash.h"
#include "net/http.h"
#include "platform/process.h"
#include "util.h"

namespace vc::provision {
namespace fs = std::filesystem;
using nlohmann::json;

namespace {

const char* kSherpaRepo = "k2-fsa/sherpa-onnx";

struct Remote {
    std::string repo, tag, asset;
    std::string url() const { return "https://github.com/" + repo + "/releases/download/" + tag + "/" + asset; }
};

const Remote kSttModel{"k2-fsa/sherpa-onnx", "asr-models", "sherpa-onnx-nemo-parakeet-tdt-0.6b-v3-int8.tar.bz2"};
const Remote kTtsModel{"k2-fsa/sherpa-onnx", "tts-models", "kokoro-int8-multi-lang-v1_0.tar.bz2"};

std::string host_os() {
#ifdef __APPLE__
    return "osx";
#else
    return "linux";
#endif
}

std::string host_arch() {
#if defined(__arm64__) || defined(__aarch64__)
#ifdef __APPLE__
    return "arm64";
#else
    return "aarch64";
#endif
#elif defined(__x86_64__)
    return "x64";
#else
    return "";
#endif
}

fs::path marker(const fs::path& dir) { return dir / ".installed"; }

bool files_exist(const fs::path& dir, std::initializer_list<const char*> names) {
    std::error_code ec;
    for (auto n : names)
        if (!fs::exists(dir / n, ec)) return false;
    return true;
}

std::string runtime_api_lib(const std::string& os) {
    return to_lower(os) == "osx" ? "libsherpa-onnx-c-api.dylib" : "libsherpa-onnx-c-api.so";
}

std::string runtime_ort_lib(const std::string& os) {
    return to_lower(os) == "osx" ? "libonnxruntime.dylib" : "libonnxruntime.so";
}

// GitHub publishes "digest": "sha256:<hex>" for release assets. Empty string when unavailable.
std::string fetch_digest(const Remote& r) {
    HttpRequest req;
    req.url = "https://api.github.com/repos/" + r.repo + "/releases/tags/" + r.tag;
    req.headers = {{"Accept", "application/vnd.github+json"}};
    req.timeout_ms = 30000;
    auto resp = http_request(req);
    if (!resp.ok()) return {};
    json j = json::parse(resp.body, nullptr, false);
    if (!j.is_object() || !j.contains("assets")) return {};
    for (auto& a : j["assets"]) {
        if (a.value("name", "") == r.asset) {
            std::string d = a.value("digest", "");
            if (d.rfind("sha256:", 0) == 0) return d.substr(7);
        }
    }
    return {};
}

bool download_verified(const Remote& r, fs::path* out_archive, const ProgressFn& progress,
                       const std::atomic<bool>* cancel, std::string* err) {
    fs::path archive = app_dir() / "downloads" / r.asset;
    std::string label = "Downloading " + r.asset;
    if (progress) progress(label, 0.0);
    DownloadOptions opt;
    opt.cancel = cancel;
    opt.progress = [&](uint64_t done, uint64_t total) {
        if (progress) progress(label, total ? (double)done / (double)total : -1.0);
    };
    if (!http_download(r.url(), archive, opt, err)) return false;
    if (progress) progress("Verifying " + r.asset, -1.0);
    std::string want = fetch_digest(r);
    if (!want.empty()) {
        std::string got = sha256_file(archive);
        if (to_lower(got) != to_lower(want)) {
            std::error_code ec;
            fs::remove(archive, ec);
            if (err) *err = "checksum mismatch for " + r.asset;
            return false;
        }
        log("verified %s sha256=%s", r.asset.c_str(), got.c_str());
    } else {
        log("no published digest for %s; skipped checksum verification", r.asset.c_str());
    }
    *out_archive = archive;
    return true;
}

bool is_runtime_lib(const std::string& name) {
    if (name.rfind("lib", 0) != 0) return false;
    return name.find(".so") != std::string::npos || name.find(".dylib") != std::string::npos;
}

// Moves every shared library found under `from` (recursively) into `to`, flat, like the Windows pack layout.
void flatten_libs(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    std::vector<fs::path> found;
    for (auto& e : fs::recursive_directory_iterator(from, ec)) {
        if (!e.is_regular_file(ec) && !e.is_symlink(ec)) continue;
        if (is_runtime_lib(e.path().filename().string())) found.push_back(e.path());
    }
    for (auto& src : found) {
        fs::path dst = to / src.filename();
        fs::remove(dst, ec);
        fs::rename(src, dst, ec);
    }
}

bool install_model(const Remote& r, const fs::path& dest, bool (*check)(), const ProgressFn& progress,
                   const std::atomic<bool>* cancel, std::string* err) {
    if (check()) return true;
    fs::path archive;
    if (!download_verified(r, &archive, progress, cancel, err)) return false;
    if (progress) progress("Unpacking " + r.asset + " (this can take a minute)", -1.0);
    std::error_code ec;
    fs::remove_all(dest, ec);
    if (!extract_archive(archive, dest, {}, 1, cancel, err)) return false;
    fs::remove(archive, ec);
    write_text_file(marker(dest), "ok");
    if (!check()) {
        if (err) *err = "model archive did not contain the expected files";
        return false;
    }
    return true;
}

}  // namespace

std::string select_pack_asset(Backend b, const std::string& os, const std::string& arch) {
    const std::string o = to_lower(os), a = to_lower(arch), tag = std::string("v") + kSherpaVersion;
    auto pack = [&](const std::string& suffix) { return "sherpa-onnx-" + tag + "-" + suffix; };
    switch (b) {
    case Backend::CoreML:
        if (o != "osx") return {};
        return select_pack_asset(Backend::Cpu, os, arch);
    case Backend::Cpu:
        if (o == "osx") {
            if (a == "arm64" || a == "aarch64") return pack("osx-arm64-shared-lib.tar.bz2");
            if (a == "x64" || a == "x86_64") return pack("osx-x64-shared-lib.tar.bz2");
        } else if (o == "linux") {
            if (a == "x64" || a == "x86_64") return pack("linux-x64-shared-lib.tar.bz2");
            if (a == "aarch64" || a == "arm64") return pack("linux-aarch64-shared-cpu-lib.tar.bz2");
        }
        return {};
    case Backend::Cuda:
        if (o == "linux" && (a == "x64" || a == "x86_64"))
            return pack("cuda-12.x-cudnn-9.x-onnxruntime1.28.2-linux-x64-gpu.tar.bz2");
        return {};
    case Backend::DirectML:
        return {};
    }
    return {};
}

std::string select_pack_url(Backend b, const std::string& os, const std::string& arch) {
    std::string asset = select_pack_asset(b, os, arch);
    if (asset.empty()) return {};
    return "https://github.com/" + std::string(kSherpaRepo) + "/releases/download/v" + kSherpaVersion + "/" + asset;
}

bool pack_complete(const fs::path& dir, const std::string& os) {
    std::error_code ec;
    if (!fs::exists(marker(dir), ec)) return false;
    return fs::exists(dir / runtime_api_lib(os), ec) && fs::exists(dir / runtime_ort_lib(os), ec);
}

fs::path pack_dir(Backend b) {
#ifdef __APPLE__
    // The macOS CPU pack's onnxruntime already contains the CoreML execution provider, so CoreML shares its directory.
    if (b == Backend::CoreML) b = Backend::Cpu;
#endif
    return app_dir() / "packs" / backend_name(b);
}
fs::path stt_dir() { return app_dir() / "models" / "parakeet-tdt-0.6b-v3-int8"; }
fs::path tts_dir() { return app_dir() / "models" / "kokoro-int8-multi-lang-v1_0"; }

bool pack_installed(Backend b) { return pack_complete(pack_dir(b), host_os()); }
bool stt_installed() {
    return files_exist(stt_dir(), {".installed"}) &&
           files_exist(stt_dir(), {"encoder.int8.onnx", "decoder.int8.onnx", "joiner.int8.onnx", "tokens.txt"});
}
bool tts_installed() {
    return files_exist(tts_dir(), {".installed"}) && files_exist(tts_dir(), {"model.int8.onnx", "voices.bin", "tokens.txt"});
}

bool extract_archive(const fs::path& archive, const fs::path& dest, const std::vector<std::string>& patterns, int strip,
                     const std::atomic<bool>* cancel, std::string* err) {
    if (cancel && cancel->load()) {
        if (err) *err = "cancelled";
        return false;
    }
    std::error_code ec;
    fs::create_directories(dest, ec);
    std::vector<std::string> argv = {"tar", "-x", "-f", archive.string(), "-C", dest.string()};
    if (strip > 0) {
        argv.push_back("--strip-components");
        argv.push_back(std::to_string(strip));
    }
    for (auto& p : patterns) argv.push_back(p);
    platform::ProcessOptions opt;
    opt.timeout_ms = 30 * 60 * 1000;
    opt.max_output = 2000;
    auto r = platform::run_process(argv, opt);
    if (cancel && cancel->load()) {
        if (err) *err = "cancelled";
        return false;
    }
    if (!r.started) {
        if (err) *err = "cannot run tar: " + r.error;
        return false;
    }
    if (r.timed_out) {
        if (err) *err = "extraction timed out";
        return false;
    }
    if (r.exit_code != 0) {
        if (err) *err = "extraction failed (tar exit code " + std::to_string(r.exit_code) + ")";
        return false;
    }
    return true;
}

bool install_pack(Backend b, const ProgressFn& progress, const std::atomic<bool>* cancel, std::string* err) {
    if (pack_installed(b)) return true;
    std::string asset = select_pack_asset(b, host_os(), host_arch());
    if (asset.empty()) {
        if (err) *err = backend_label(b) + " runtime is not available on this platform";
        return false;
    }
    Remote r{kSherpaRepo, std::string("v") + kSherpaVersion, asset};
    fs::path archive;
    if (!download_verified(r, &archive, progress, cancel, err)) return false;
    if (progress) progress("Installing " + backend_label(b) + " runtime", -1.0);

    fs::path dest = pack_dir(b), tmp = dest;
    tmp += ".tmp";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::remove_all(dest, ec);
    fs::create_directories(tmp, ec);
    // Packs contain <asset-name>/{lib,bin,include} (the -lib assets only lib/): strip the top directory, then
    // collect every shared library into the flat pack directory.
    if (!extract_archive(archive, tmp, {}, 1, cancel, err)) {
        fs::remove_all(tmp, ec);
        return false;
    }
    fs::create_directories(dest, ec);
    flatten_libs(tmp, dest);
    fs::remove_all(tmp, ec);
    fs::remove(archive, ec);
    const std::string o = host_os();
    if (!files_exist(dest, {runtime_api_lib(o).c_str(), runtime_ort_lib(o).c_str()})) {
        if (err) *err = "runtime pack is missing expected libraries";
        return false;
    }
    write_text_file(marker(dest), kSherpaVersion);
    return true;
}

bool install_stt(const ProgressFn& p, const std::atomic<bool>* c, std::string* e) {
    return install_model(kSttModel, stt_dir(), stt_installed, p, c, e);
}
bool install_tts(const ProgressFn& p, const std::atomic<bool>* c, std::string* e) {
    return install_model(kTtsModel, tts_dir(), tts_installed, p, c, e);
}

EnsureResult ensure_all(const std::vector<Backend>& chain, const ProgressFn& progress, const std::atomic<bool>* cancel,
                        const std::atomic<bool>* skip_gpu) {
    EnsureResult res;
    struct Step {
        double base, weight;
    };
    auto scaled = [&](Step s) {
        return [=](const std::string& what, double f) {
            if (progress) progress(what, f < 0 ? s.base : s.base + s.weight * f);
        };
    };
    std::string err;

    // 1. CPU runtime: the guaranteed fallback.
    if (!install_pack(Backend::Cpu, scaled({0.00, 0.04}), cancel, &err)) {
        res.error = "Speech runtime: " + err;
        return res;
    }

    // 2. Preferred GPU runtime (best effort).
    for (Backend b : chain) {
        if (b == Backend::Cpu) break;
        if (pack_installed(b)) break;
        if (skip_gpu && skip_gpu->load()) {
            res.unavailable.push_back(b);
            continue;
        }
        std::string gerr;
        if (progress) progress("Downloading " + backend_label(b) + " runtime", 0.04);
        if (install_pack(b, scaled({0.04, 0.12}), skip_gpu ? skip_gpu : cancel, &gerr)) break;
        log("GPU runtime %s unavailable: %s", backend_name(b), gerr.c_str());
        res.unavailable.push_back(b);
        if (cancel && cancel->load()) {
            res.error = "cancelled";
            return res;
        }
    }

    // 3. Models
    if (!install_stt(scaled({0.16, 0.70}), cancel, &err)) {
        res.error = "Speech model: " + err;
        return res;
    }
    if (!install_tts(scaled({0.86, 0.14}), cancel, &err)) {
        res.error = "Voice model: " + err;
        return res;
    }
    if (progress) progress("Ready", 1.0);
    res.ok = true;
    return res;
}

}  // namespace vc::provision
