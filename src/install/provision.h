#pragma once
#include <atomic>
#include <filesystem>
#include <functional>
#include <string>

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

// Extract with the OS-bundled bsdtar. patterns: member globs (empty = everything); strip: leading path components to drop.
bool extract_archive(const std::filesystem::path& archive, const std::filesystem::path& dest,
                     const std::vector<std::string>& patterns, int strip, const std::atomic<bool>* cancel,
                     std::string* err);

}  // namespace provision
}  // namespace vc
