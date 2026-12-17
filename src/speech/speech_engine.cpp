#include "speech/speech_engine.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <thread>

#include "install/provision.h"
#include "sherpa-onnx/c-api/c-api.h"
#include "util.h"

namespace vc {
namespace fs = std::filesystem;

namespace {
bool g_runtime_loaded = false;

// Delay-load failures raise an SEH exception; keep the probe out of any C++ unwinding frames.
bool probe_symbol_call() {
    __try {
        const char* v = SherpaOnnxGetVersionStr();
        return v != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::string find_file(const fs::path& dir, const wchar_t* ext_or_name, bool by_ext) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator(dir, ec)) {
        std::wstring n = e.path().filename().wstring();
        if (by_ext ? e.path().extension() == ext_or_name : n == ext_or_name) return narrow(e.path().wstring());
    }
    return {};
}
}  // namespace

bool load_sherpa_runtime(const fs::path& pack, std::string* err) {
    if (g_runtime_loaded) return true;
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_USER_DIRS);
    AddDllDirectory(pack.c_str());
    SetDllDirectoryW(pack.c_str());  // delay-load helper uses the classic search path
    // Preload by absolute path so the pack's onnxruntime.dll wins over any copy in System32 (WinML ships an old one).
    HMODULE ort = LoadLibraryExW((pack / L"onnxruntime.dll").c_str(), nullptr,
                                 LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!ort) {
        if (err) *err = "cannot load onnxruntime.dll from " + narrow(pack.wstring()) + " (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    HMODULE api = LoadLibraryExW((pack / L"sherpa-onnx-c-api.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!api) {
        if (err) *err = "cannot load sherpa-onnx-c-api.dll (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    if (!probe_symbol_call()) {
        if (err) *err = "sherpa-onnx runtime failed to initialise";
        return false;
    }
    g_runtime_loaded = true;
    log("sherpa-onnx runtime %s loaded from %s", SherpaOnnxGetVersionStr(), narrow(pack.wstring()).c_str());
    return true;
}

SpeechEngine::~SpeechEngine() {
    if (recognizer_) SherpaOnnxDestroyOfflineRecognizer(static_cast<const SherpaOnnxOfflineRecognizer*>(recognizer_));
    if (tts_) SherpaOnnxDestroyOfflineTts(static_cast<const SherpaOnnxOfflineTts*>(tts_));
}

SpeechEngine::InitResult SpeechEngine::init(const std::vector<Backend>& chain, bool want_tts) {
    InitResult res;
    if (!provision::stt_installed()) { res.error = "Speech model not installed"; return res; }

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
    std::string enc = narrow((stt / L"encoder.int8.onnx").wstring());
    std::string dec = narrow((stt / L"decoder.int8.onnx").wstring());
    std::string joi = narrow((stt / L"joiner.int8.onnx").wstring());
    std::string tok = narrow((stt / L"tokens.txt").wstring());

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
    const SherpaOnnxOfflineRecognizer* rec = SherpaOnnxCreateOfflineRecognizer(&cfg);
    if (!rec) {
        res.error = std::string("Could not create the speech recognizer on ") + backend_label(chosen);
        if (chosen != Backend::Cpu) { res.newly_failed.push_back(chosen); res.needs_restart = true; }
        return res;
    }
    recognizer_ = rec;

    // Smoke test: decoding half a second of silence must succeed without throwing.
    try {
        std::vector<float> silence(8000, 0.f);
        (void)transcribe(silence);
    } catch (...) {
        res.error = "Speech recognizer smoke test failed";
        SherpaOnnxDestroyOfflineRecognizer(rec);
        recognizer_ = nullptr;
        if (chosen != Backend::Cpu) { res.newly_failed.push_back(chosen); res.needs_restart = true; }
        return res;
    }

    if (want_tts && provision::tts_installed()) {
        auto d = provision::tts_dir();
        std::string model = narrow((d / L"model.int8.onnx").wstring());
        std::string voices = narrow((d / L"voices.bin").wstring());
        std::string tokens = narrow((d / L"tokens.txt").wstring());
        std::string lex = narrow((d / L"lexicon-us-en.txt").wstring());
        std::string dict = narrow((d / L"dict").wstring());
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
        tts_ = SherpaOnnxCreateOfflineTts(&tc);
        if (!tts_) log("Kokoro TTS could not be created; spoken feedback disabled");
    }

    res.ok = true;
    res.backend = chosen;
    log("speech engine ready on %s (tts=%s)", backend_name(chosen), tts_ ? "yes" : "no");
    return res;
}

std::string SpeechEngine::transcribe(const std::vector<float>& samples) {
    if (!recognizer_) return {};
    std::lock_guard<std::mutex> lk(stt_mu_);
    auto* rec = static_cast<const SherpaOnnxOfflineRecognizer*>(recognizer_);
    // Pad with a little trailing silence; very short clips decode more reliably.
    std::vector<float> audio(samples);
    audio.resize(audio.size() + 4000, 0.f);
    const SherpaOnnxOfflineStream* s = SherpaOnnxCreateOfflineStream(rec);
    SherpaOnnxAcceptWaveformOffline(s, 16000, audio.data(), (int32_t)audio.size());
    SherpaOnnxDecodeOfflineStream(rec, s);
    const SherpaOnnxOfflineRecognizerResult* r = SherpaOnnxGetOfflineStreamResult(s);
    std::string text = r && r->text ? r->text : "";
    if (r) SherpaOnnxDestroyOfflineRecognizerResult(r);
    SherpaOnnxDestroyOfflineStream(s);
    return trim(text);
}

bool SpeechEngine::synthesize(const std::string& text, int speaker, float speed, std::vector<float>& out, int& rate) {
    if (!tts_ || text.empty()) return false;
    std::lock_guard<std::mutex> lk(tts_mu_);
    auto* tts = static_cast<const SherpaOnnxOfflineTts*>(tts_);
    int n = SherpaOnnxOfflineTtsNumSpeakers(tts);
    if (n > 0) speaker = std::clamp(speaker, 0, n - 1);
    const SherpaOnnxGeneratedAudio* a = SherpaOnnxOfflineTtsGenerate(tts, text.c_str(), speaker, speed);
    if (!a || a->n <= 0) {
        if (a) SherpaOnnxDestroyOfflineTtsGeneratedAudio(a);
        return false;
    }
    out.assign(a->samples, a->samples + a->n);
    rate = a->sample_rate;
    SherpaOnnxDestroyOfflineTtsGeneratedAudio(a);
    return true;
}

}  // namespace vc
