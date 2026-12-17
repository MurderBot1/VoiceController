#include "install/provision.h"

#include <windows.h>

#include <fstream>
#include <nlohmann/json.hpp>

#include "net/hash.h"
#include "net/http.h"
#include "util.h"

namespace vc::provision {
namespace fs = std::filesystem;
using nlohmann::json;

namespace {

struct Remote {
    std::string repo, tag, asset;
    std::string url() const { return "https://github.com/" + repo + "/releases/download/" + tag + "/" + asset; }
};

const Remote kCpuPack{"k2-fsa/sherpa-onnx", "v2.0.4", "sherpa-onnx-v2.0.4-win-x64-shared-MT-Release.tar.bz2"};
const Remote kCudaPack{"k2-fsa/sherpa-onnx", "v2.0.4",
                       "sherpa-onnx-v2.0.4-cuda-12.x-cudnn-9.x-onnxruntime1.28.2-win-x64-cuda.tar.bz2"};
// Built by this repo's CI (workflow "directml-pack"); 404 until published -> backend treated as unavailable.
const Remote kDirectMlPack{"MurderBot1/VoiceController", "packs-v2.0.4", "sherpa-onnx-v2.0.4-directml-win-x64.zip"};
const Remote kSttModel{"k2-fsa/sherpa-onnx", "asr-models", "sherpa-onnx-nemo-parakeet-tdt-0.6b-v3-int8.tar.bz2"};
const Remote kTtsModel{"k2-fsa/sherpa-onnx", "tts-models", "kokoro-int8-multi-lang-v1_0.tar.bz2"};

const Remote& pack_remote(Backend b) {
    switch (b) {
    case Backend::Cuda: return kCudaPack;
    case Backend::DirectML: return kDirectMlPack;
    default: return kCpuPack;
    }
}

fs::path marker(const fs::path& dir) { return dir / L".installed"; }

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

bool download_verified(const Remote& r, fs::path* out_archive, const ProgressFn& progress, const std::atomic<bool>* cancel,
                       std::string* err) {
    fs::path archive = app_dir() / L"downloads" / widen(r.asset);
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

void flatten_dlls(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    for (auto& e : fs::recursive_directory_iterator(from, ec)) {
        if (e.is_regular_file(ec) && to_lower(e.path().extension().string()) == ".dll") {
            fs::path dst = to / e.path().filename();
            fs::remove(dst, ec);
            fs::rename(e.path(), dst, ec);
        }
    }
}

bool files_exist(const fs::path& dir, std::initializer_list<const wchar_t*> names) {
    std::error_code ec;
    for (auto n : names) if (!fs::exists(dir / n, ec)) return false;
    return true;
}

}  // namespace

fs::path pack_dir(Backend b) { return app_dir() / L"packs" / widen(backend_name(b)); }
fs::path stt_dir() { return app_dir() / L"models" / L"parakeet-tdt-0.6b-v3-int8"; }
fs::path tts_dir() { return app_dir() / L"models" / L"kokoro-int8-multi-lang-v1_0"; }

bool pack_installed(Backend b) {
    auto d = pack_dir(b);
    return fs::exists(marker(d)) && files_exist(d, {L"sherpa-onnx-c-api.dll", L"onnxruntime.dll"});
}
bool stt_installed() {
    auto d = stt_dir();
    return fs::exists(marker(d)) && files_exist(d, {L"encoder.int8.onnx", L"decoder.int8.onnx", L"joiner.int8.onnx", L"tokens.txt"});
}
bool tts_installed() {
    auto d = tts_dir();
    return fs::exists(marker(d)) && files_exist(d, {L"model.int8.onnx", L"voices.bin", L"tokens.txt"});
}

bool extract_archive(const fs::path& archive, const fs::path& dest, const std::vector<std::string>& patterns, int strip,
                     const std::atomic<bool>* cancel, std::string* err) {
    wchar_t sysdir[MAX_PATH];
    GetSystemDirectoryW(sysdir, MAX_PATH);
    fs::path tar = fs::path(sysdir) / L"tar.exe";
    std::error_code ec;
    fs::create_directories(dest, ec);
    std::wstring cmd = L"\"" + tar.wstring() + L"\" -xf \"" + archive.wstring() + L"\" -C \"" + dest.wstring() + L"\"";
    if (strip > 0) cmd += L" --strip-components " + std::to_wstring(strip);
    for (auto& p : patterns) cmd += L" \"" + widen(p) + L"\"";

    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring mutable_cmd = cmd;
    if (!CreateProcessW(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        if (err) *err = "cannot run tar.exe (Windows 10 1803+ is required)";
        return false;
    }
    for (;;) {
        DWORD w = WaitForSingleObject(pi.hProcess, 250);
        if (w == WAIT_OBJECT_0) break;
        if (cancel && cancel->load()) {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            if (err) *err = "cancelled";
            return false;
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (code != 0) {
        if (err) *err = "extraction failed (tar exit code " + std::to_string(code) + ")";
        return false;
    }
    return true;
}

bool install_pack(Backend b, const ProgressFn& progress, const std::atomic<bool>* cancel, std::string* err) {
    if (pack_installed(b)) return true;
    const Remote& r = pack_remote(b);
    fs::path archive;
    if (!download_verified(r, &archive, progress, cancel, err)) return false;
    if (progress) progress(std::string("Installing ") + backend_label(b) + " runtime", -1.0);

    fs::path dest = pack_dir(b), tmp = dest;
    tmp += L".tmp";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::remove_all(dest, ec);
    fs::create_directories(dest, ec);
    if (!extract_archive(archive, tmp, {"*.dll"}, 0, cancel, err)) return false;
    flatten_dlls(tmp, dest);
    fs::remove_all(tmp, ec);
    fs::remove(archive, ec);
    if (!files_exist(dest, {L"sherpa-onnx-c-api.dll", L"onnxruntime.dll"})) {
        if (err) *err = "runtime pack is missing expected DLLs";
        return false;
    }
    write_text_file(marker(dest), kSherpaVersion);
    return true;
}

static bool install_model(const Remote& r, const fs::path& dest, bool (*check)(), const ProgressFn& progress,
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

bool install_stt(const ProgressFn& p, const std::atomic<bool>* c, std::string* e) {
    return install_model(kSttModel, stt_dir(), stt_installed, p, c, e);
}
bool install_tts(const ProgressFn& p, const std::atomic<bool>* c, std::string* e) {
    return install_model(kTtsModel, tts_dir(), tts_installed, p, c, e);
}

EnsureResult ensure_all(const std::vector<Backend>& chain, const ProgressFn& progress, const std::atomic<bool>* cancel,
                        const std::atomic<bool>* skip_gpu) {
    EnsureResult res;
    struct Step { double base, weight; };
    auto scaled = [&](Step s) {
        return [=](const std::string& what, double f) { if (progress) progress(what, f < 0 ? s.base : s.base + s.weight * f); };
    };
    std::string err;

    // 1. CPU runtime: the guaranteed fallback.
    if (!install_pack(Backend::Cpu, scaled({0.00, 0.04}), cancel, &err)) { res.error = "Speech runtime: " + err; return res; }

    // 2. Preferred GPU runtime (best effort).
    for (Backend b : chain) {
        if (b == Backend::Cpu) break;
        if (pack_installed(b)) break;
        if (skip_gpu && skip_gpu->load()) { res.unavailable.push_back(b); continue; }
        std::string gerr;
        if (progress) progress(std::string("Downloading ") + backend_label(b) + " runtime", 0.04);
        if (install_pack(b, scaled({0.04, 0.12}), skip_gpu ? skip_gpu : cancel, &gerr)) break;
        log("GPU runtime %s unavailable: %s", backend_name(b), gerr.c_str());
        res.unavailable.push_back(b);
        if (cancel && cancel->load()) { res.error = "cancelled"; return res; }
    }

    // 3. Models
    if (!install_stt(scaled({0.16, 0.70}), cancel, &err)) { res.error = "Speech model: " + err; return res; }
    if (!install_tts(scaled({0.86, 0.14}), cancel, &err)) { res.error = "Voice model: " + err; return res; }
    if (progress) progress("Ready", 1.0);
    res.ok = true;
    return res;
}

}  // namespace vc::provision
