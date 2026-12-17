// macOS/Linux SpeechEngine (Windows uses src/speech/speech_engine.cpp).
// The sherpa-onnx runtime is not linked into the app: the downloadable pack's libsherpa-onnx-c-api and
// libonnxruntime are dlopen'd from the pack directory and the ~14 C-API functions used by the engine are bound
// through a small function-pointer table, so GPU packs (CoreML / CUDA) stay optional and share one code path.
#include "speech/speech_engine.h"

#include <dlfcn.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "install/provision.h"
#include "sherpa-onnx/c-api/c-api.h"
#include "util.h"

namespace vc {
namespace fs = std::filesystem;

namespace {

struct SherpaApi {
    const char* (*GetVersionStr)();
    const SherpaOnnxOfflineRecognizer* (*CreateOfflineRecognizer)(const SherpaOnnxOfflineRecognizerConfig*);
    void (*DestroyOfflineRecognizer)(const SherpaOnnxOfflineRecognizer*);
    const SherpaOnnxOfflineStream* (*CreateOfflineStream)(const SherpaOnnxOfflineRecognizer*);
    void (*DestroyOfflineStream)(const SherpaOnnxOfflineStream*);
    void (*AcceptWaveformOffline)(const SherpaOnnxOfflineStream*, int32_t, const float*, int32_t);
    void (*DecodeOfflineStream)(const SherpaOnnxOfflineRecognizer*, const SherpaOnnxOfflineStream*);
    const SherpaOnnxOfflineRecognizerResult* (*GetOfflineStreamResult)(const SherpaOnnxOfflineStream*);
    void (*DestroyOfflineRecognizerResult)(const SherpaOnnxOfflineRecognizerResult*);
    const SherpaOnnxOfflineTts* (*CreateOfflineTts)(const SherpaOnnxOfflineTtsConfig*);
    void (*DestroyOfflineTts)(const SherpaOnnxOfflineTts*);
    int32_t (*OfflineTtsNumSpeakers)(const SherpaOnnxOfflineTts*);
    const SherpaOnnxGeneratedAudio* (*OfflineTtsGenerate)(const SherpaOnnxOfflineTts*, const char*, int32_t, float);
    void (*DestroyOfflineTtsGeneratedAudio)(const SherpaOnnxGeneratedAudio*);
};

std::mutex g_mu;
bool g_runtime_loaded = false;
void* g_ort_handle = nullptr;
void* g_api_handle = nullptr;
SherpaApi g_api{};

template <typename T>
bool bind_symbol(void* lib, const char* name, T& out, std::string* missing) {
    void* sym = dlsym(lib, name);
    if (!sym) {
        if (!missing->empty()) *missing += ", ";
        *missing += name;
        return false;
    }
    out = reinterpret_cast<T>(sym);
    return true;
}

#ifdef __APPLE__
constexpr const char* kOrtLibrary = "libonnxruntime.dylib";
constexpr const char* kApiLibrary = "libsherpa-onnx-c-api.dylib";
#else
constexpr const char* kOrtLibrary = "libonnxruntime.so";
constexpr const char* kApiLibrary = "libsherpa-onnx-c-api.so";
#endif

}  // namespace

bool load_sherpa_runtime(const fs::path& pack, std::string* err) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_runtime_loaded) return true;

    // Preload onnxruntime by absolute path (RTLD_GLOBAL) so libsherpa-onnx-c-api's LIBDEPENDENCY resolves to the
    // pack's copy and the provider libraries (CUDA) next to it are found by onnxruntime itself.
    if (!g_ort_handle) {
        g_ort_handle = dlopen((pack / kOrtLibrary).c_str(), RTLD_NOW | RTLD_GLOBAL);
        if (!g_ort_handle) {
            const char* e = dlerror();
            if (err) *err = std::string("cannot load ") + kOrtLibrary + " from " + pack.string() + ": " +
                            (e ? e : "unknown error");
            return false;
        }
    }
    void* api = dlopen((pack / kApiLibrary).c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (!api) {
        const char* e = dlerror();
        if (err) *err = std::string("cannot load ") + kApiLibrary + ": " + (e ? e : "unknown error");
        return false;
    }

    SherpaApi a{};
    std::string missing;
    bind_symbol(api, "SherpaOnnxGetVersionStr", a.GetVersionStr, &missing);
    bind_symbol(api, "SherpaOnnxCreateOfflineRecognizer", a.CreateOfflineRecognizer, &missing);
    bind_symbol(api, "SherpaOnnxDestroyOfflineRecognizer", a.DestroyOfflineRecognizer, &missing);
    bind_symbol(api, "SherpaOnnxCreateOfflineStream", a.CreateOfflineStream, &missing);
    bind_symbol(api, "SherpaOnnxDestroyOfflineStream", a.DestroyOfflineStream, &missing);
    bind_symbol(api, "SherpaOnnxAcceptWaveformOffline", a.AcceptWaveformOffline, &missing);
    bind_symbol(api, "SherpaOnnxDecodeOfflineStream", a.DecodeOfflineStream, &missing);
    bind_symbol(api, "SherpaOnnxGetOfflineStreamResult", a.GetOfflineStreamResult, &missing);
    bind_symbol(api, "SherpaOnnxDestroyOfflineRecognizerResult", a.DestroyOfflineRecognizerResult, &missing);
    bind_symbol(api, "SherpaOnnxCreateOfflineTts", a.CreateOfflineTts, &missing);
    bind_symbol(api, "SherpaOnnxDestroyOfflineTts", a.DestroyOfflineTts, &missing);
    bind_symbol(api, "SherpaOnnxOfflineTtsNumSpeakers", a.OfflineTtsNumSpeakers, &missing);
    bind_symbol(api, "SherpaOnnxOfflineTtsGenerate", a.OfflineTtsGenerate, &missing);
    bind_symbol(api, "SherpaOnnxDestroyOfflineTtsGeneratedAudio", a.DestroyOfflineTtsGeneratedAudio, &missing);
    if (!missing.empty()) {
        dlclose(api);
        if (err) *err = "sherpa-onnx runtime is missing symbols: " + missing;
        return false;
    }

    const char* v = a.GetVersionStr();
    if (!v) {
        dlclose(api);
        if (err) *err = "sherpa-onnx runtime failed to initialise";
        return false;
    }
    g_api = a;
    g_api_handle = api;
    g_runtime_loaded = true;
    log("sherpa-onnx runtime %s loaded from %s", v, pack.string().c_str());
    return true;
}

SpeechEngine::~SpeechEngine() {
    if (recognizer_ && g_api.DestroyOfflineRecognizer)
        g_api.DestroyOfflineRecognizer(static_cast<const SherpaOnnxOfflineRecognizer*>(recognizer_));
    if (tts_ && g_api.DestroyOfflineTts) g_api.DestroyOfflineTts(static_cast<const SherpaOnnxOfflineTts*>(tts_));
}

SpeechEngine::InitResult SpeechEngine::init(const std::vector<Backend>& chain, bool want_tts) {
    InitResult res;
    if (!provision::stt_installed()) {
        res.error = "Speech model not installed";
        return res;
    }

    bool runtime_loaded_here = false;
    Backend chosen = Backend::Cpu;
    for (Backend b : chain) {
        if (!provision::pack_installed(b)) {
            log("backend %s skipped: runtime pack not installed", backend_name(b));
            continue;
        }
        std::string err;
        if (!load_sherpa_runtime(provision::pack_dir(b), &err)) {
            log("backend %s failed to load: %s", backend_name(b), err.c_str());
            res.error = err;
            if (b != Backend::Cpu) res.newly_failed.push_back(b);
            if (g_runtime_loaded) break;
            continue;
        }
        runtime_loaded_here = true;
        chosen = b;
        break;
    }
    if (!runtime_loaded_here) {
        if (res.error.empty()) res.error = "No speech runtime installed";
        return res;
    }
    backend_ = chosen;

    const unsigned threads = std::clamp(std::thread::hardware_concurrency() / 2, 2u, 6u);
    auto stt = provision::stt_dir();
    std::string enc = (stt / "encoder.int8.onnx").string();
    std::string dec = (stt / "decoder.int8.onnx").string();
    std::string joi = (stt / "joiner.int8.onnx").string();
    std::string tok = (stt / "tokens.txt").string();

    SherpaOnnxOfflineRecognizerConfig cfg;
    std::memset(&cfg, 0, sizeof(cfg));
    cfg.feat_config.sample_rate = 16000;
    cfg.feat_config.feature_dim = 80;
    cfg.model_config.transducer.encoder = enc.c_str();
    cfg.model_config.transducer.decoder = dec.c_str();
    cfg.model_config.transducer.joiner = joi.c_str();
    cfg.model_config.tokens = tok.c_str();
    cfg.model_config.num_threads = (int)threads;
    cfg.model_config.provider = backend_provider(chosen);
    cfg.model_config.model_type = "nemo_transducer";
    cfg.decoding_method = "greedy_search";
    const SherpaOnnxOfflineRecognizer* rec = g_api.CreateOfflineRecognizer(&cfg);
    if (!rec) {
        res.error = std::string("Could not create the speech recognizer on ") + backend_label(chosen);
        if (chosen != Backend::Cpu) {
            res.newly_failed.push_back(chosen);
            res.needs_restart = true;
        }
        return res;
    }
    recognizer_ = rec;

    // Smoke test: decoding half a second of silence must succeed.
    try {
        std::vector<float> silence(8000, 0.f);
        (void)transcribe(silence);
    } catch (...) {
        res.error = "Speech recognizer smoke test failed";
        g_api.DestroyOfflineRecognizer(rec);
        recognizer_ = nullptr;
        if (chosen != Backend::Cpu) {
            res.newly_failed.push_back(chosen);
            res.needs_restart = true;
        }
        return res;
    }

    if (want_tts && provision::tts_installed()) {
        auto d = provision::tts_dir();
        std::string model = (d / "model.int8.onnx").string();
        std::string voices = (d / "voices.bin").string();
        std::string tokens = (d / "tokens.txt").string();
        std::string lex = (d / "lexicon-us-en.txt").string();
        std::string dict = (d / "dict").string();
        SherpaOnnxOfflineTtsConfig tc;
        std::memset(&tc, 0, sizeof(tc));
        tc.model.kokoro.model = model.c_str();
        tc.model.kokoro.voices = voices.c_str();
        tc.model.kokoro.tokens = tokens.c_str();
        tc.model.kokoro.dict_dir = dict.c_str();
        tc.model.kokoro.lexicon = lex.c_str();
        tc.model.kokoro.length_scale = 1.0f;
        tc.model.num_threads = (int)threads;
        tc.model.provider = "cpu";  // Kokoro-82M is fast on CPU and keeps VRAM free
        tc.max_num_sentences = 1;
        tts_ = g_api.CreateOfflineTts(&tc);
        if (!tts_) log("Kokoro TTS could not be created; spoken feedback disabled");
    }

    res.ok = true;
    res.backend = chosen;
    log("speech engine ready on %s (tts=%s)", backend_name(chosen), tts_ ? "yes" : "no");
    return res;
}

std::string SpeechEngine::transcribe(const std::vector<float>& samples) {
    if (!recognizer_ || !g_runtime_loaded) return {};
    std::lock_guard<std::mutex> lk(stt_mu_);
    auto* rec = static_cast<const SherpaOnnxOfflineRecognizer*>(recognizer_);
    // Pad with a little trailing silence; very short clips decode more reliably.
    std::vector<float> audio(samples);
    audio.resize(audio.size() + 4000, 0.f);
    const SherpaOnnxOfflineStream* s = g_api.CreateOfflineStream(rec);
    if (!s) return {};
    g_api.AcceptWaveformOffline(s, 16000, audio.data(), (int32_t)audio.size());
    g_api.DecodeOfflineStream(rec, s);
    const SherpaOnnxOfflineRecognizerResult* r = g_api.GetOfflineStreamResult(s);
    std::string text = r && r->text ? r->text : "";
    if (r) g_api.DestroyOfflineRecognizerResult(r);
    g_api.DestroyOfflineStream(s);
    return trim(text);
}

bool SpeechEngine::synthesize(const std::string& text, int speaker, float speed, std::vector<float>& out, int& rate) {
    if (!tts_ || !g_runtime_loaded || text.empty()) return false;
    std::lock_guard<std::mutex> lk(tts_mu_);
    auto* tts = static_cast<const SherpaOnnxOfflineTts*>(tts_);
    int n = g_api.OfflineTtsNumSpeakers(tts);
    if (n > 0) speaker = std::clamp(speaker, 0, n - 1);
    const SherpaOnnxGeneratedAudio* a = g_api.OfflineTtsGenerate(tts, text.c_str(), speaker, speed);
    if (!a || a->n <= 0) {
        if (a) g_api.DestroyOfflineTtsGeneratedAudio(a);
        return false;
    }
    out.assign(a->samples, a->samples + a->n);
    rate = a->sample_rate;
    g_api.DestroyOfflineTtsGeneratedAudio(a);
    return true;
}

}  // namespace vc
