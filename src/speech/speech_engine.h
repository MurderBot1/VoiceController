#pragma once
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "app/config.h"
#include "hw/backend_select.h"
#include "hw/gpu_detect.h"

namespace vc {

// Local speech-to-text (Parakeet TDT 0.6B v3) and text-to-speech (Kokoro-82M) behind one interface.
// The inference backend (CUDA / DirectML / CPU) comes from the hardware-detected fallback chain.
class SpeechEngine {
public:
    struct InitResult {
        bool ok = false;
        Backend backend = Backend::Cpu;
        std::string error;
        bool needs_restart = false;  // a GPU backend failed after its DLLs were loaded; relaunch to try the next one
        std::vector<Backend> newly_failed;
    };

    ~SpeechEngine();
    // Loads the first usable backend in `chain` (missing packs are skipped), creates the recognizer
    // and synthesizer and smoke-tests them.
    InitResult init(const std::vector<Backend>& chain, bool want_tts);

    bool ready() const { return recognizer_ != nullptr; }
    bool tts_ready() const { return tts_ != nullptr; }
    Backend backend() const { return backend_; }

    std::string transcribe(const std::vector<float>& samples16k);
    bool synthesize(const std::string& text, int speaker, float speed, std::vector<float>& out, int& sample_rate);

private:
    std::mutex stt_mu_, tts_mu_;
    const void* recognizer_ = nullptr;
    const void* tts_ = nullptr;
    Backend backend_ = Backend::Cpu;
};

// Loads onnxruntime.dll and sherpa-onnx-c-api.dll from `pack_dir` (the exe links the latter lazily).
bool load_sherpa_runtime(const std::filesystem::path& pack_dir, std::string* err);

}  // namespace vc
