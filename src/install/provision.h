#pragma once
#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "hw/backend_select.h"

namespace vc {

// what: short description of the current step; fraction: 0..1, or <0 when unknown.
using ProgressFn = std::function<void(const std::string& what, double fraction)>;

// Downloads/extracts the on-demand pieces that are too big for the single exe:
// the speech runtime "pack" per backend, and the STT/TTS models. All operations are
// idempotent (a marker file records a completed install) and SHA-256 verified when
// GitHub publishes an asset digest.
namespace provision {

constexpr const char* kSherpaVersion = "2.0.4";

std::filesystem::path pack_dir(Backend b);
std::filesystem::path stt_dir();
std::filesystem::path tts_dir();

bool pack_installed(Backend b);
bool stt_installed();
bool tts_installed();

bool install_pack(Backend b, const ProgressFn& progress, const std::atomic<bool>* cancel, std::string* err);
bool install_stt(const ProgressFn& progress, const std::atomic<bool>* cancel, std::string* err);
bool install_tts(const ProgressFn& progress, const std::atomic<bool>* cancel, std::string* err);

// Extract a downloaded archive (Windows: the built-in unpacker; elsewhere: the system tar). patterns: member globs such as
// "*.dll" (empty = everything); strip: leading path components to drop.
bool extract_archive(const std::filesystem::path& archive, const std::filesystem::path& dest,
                     const std::vector<std::string>& patterns, int strip, const std::atomic<bool>* cancel,
                     std::string* err);

// --- Pure helpers for the macOS/Linux runtime packs (implemented in src/posix/provision_unix.cpp; unit tested) ---
// os: "osx" | "linux"; arch: "arm64" | "x64" | "aarch64". Returns the sherpa-onnx release asset file name, or ""
// when no runtime pack exists for that backend/platform (DirectML is Windows-only; CUDA has no macOS/aarch64 pack;
// CoreML is provided by the macOS CPU pack, whose onnxruntime build includes the CoreML execution provider).
std::string select_pack_asset(Backend b, const std::string& os, const std::string& arch);
// Full download URL for select_pack_asset ("" when unavailable).
std::string select_pack_url(Backend b, const std::string& os, const std::string& arch);
// True when `dir` has the `.installed` marker and the runtime libraries for `os` (Linux .so, macOS .dylib).
bool pack_complete(const std::filesystem::path& dir, const std::string& os);

struct EnsureResult {
    bool ok = false;                       // CPU runtime + both models are present
    std::string error;
    std::vector<Backend> unavailable;      // GPU backends whose runtime pack could not be installed
};

// Makes sure everything needed to run is installed: the CPU runtime (always, as the guaranteed fallback),
// the preferred GPU runtime for this machine (best effort, skippable via `skip_gpu`), and the STT/TTS models.
// progress fraction is overall 0..1.
EnsureResult ensure_all(const std::vector<Backend>& chain, const ProgressFn& progress, const std::atomic<bool>* cancel,
                        const std::atomic<bool>* skip_gpu);

}  // namespace provision
}  // namespace vc
