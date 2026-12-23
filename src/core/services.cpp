#include "core/services.h"

#ifdef _WIN32
#include <objbase.h>
#endif

#include "app/secrets.h"
#include "audio/player.h"
#include "audio/recorder.h"
#include "hw/gpu_detect.h"
#include "install/provision.h"
#ifndef _WIN32
#include "posix/foreground.h"
#endif
#include "speech/speech_engine.h"
#ifdef _WIN32
#include "tools/capture_tools.h"
#else
#include "posix/capture_unix.h"
#endif
#include "util.h"

namespace vc::core {
namespace {

// ---------------------------------------------------------------------------------------------------- speech

class SpeechEngineBackend : public SpeechBackend {
public:
    SpeechInitResult init(const std::vector<Backend>& chain, bool want_tts) override {
        auto r = engine_.init(chain, want_tts);
        SpeechInitResult out;
        out.ok = r.ok;
        out.backend = r.backend;
        out.error = r.error;
        out.needs_restart = r.needs_restart;
        out.newly_failed = r.newly_failed;
        return out;
    }
    bool ready() const override { return engine_.ready(); }
    bool tts_ready() const override { return engine_.tts_ready(); }
    Backend backend() const override { return engine_.backend(); }
    std::string transcribe(const std::vector<float>& samples16k) override { return engine_.transcribe(samples16k); }
    bool synthesize(const std::string& text, int speaker, float speed, std::vector<float>& out, int& sample_rate) override {
        return engine_.synthesize(text, speaker, speed, out, sample_rate);
    }

private:
    SpeechEngine engine_;
};

// ---------------------------------------------------------------------------------------------------- audio

class RecorderSource : public AudioSource {
public:
    bool start(std::string* error) override { return recorder_.start(error); }
    std::vector<float> stop() override { return recorder_.stop(); }
    float level() const override { return recorder_.level(); }
    bool recording() const override { return recorder_.recording(); }
    int sample_rate() const { return Recorder::kSampleRate; }

private:
    Recorder recorder_;
};

class PlayerSink : public AudioSink {
public:
    void play(const std::vector<float>& samples, int sample_rate, const std::atomic<bool>* cancel) override {
        player_.play(samples, sample_rate, cancel);
    }
    void stop() override { player_.stop(); }
    bool playing() const override { return player_.playing(); }

private:
    Player player_;
};

// ---------------------------------------------------------------------------------------------------- provisioning

class ProvisionAdapter : public Provisioner {
public:
    bool pack_installed(Backend b) override { return provision::pack_installed(b); }
    bool stt_installed() override { return provision::stt_installed(); }
    bool tts_installed() override { return provision::tts_installed(); }
    EnsureOutcome ensure_all(const std::vector<Backend>& chain, const ProgressFn& progress, const std::atomic<bool>* cancel,
                             const std::atomic<bool>* skip_gpu) override {
        auto r = provision::ensure_all(chain, progress, cancel, skip_gpu);
        EnsureOutcome out;
        out.ok = r.ok;
        out.error = r.error;
        out.unavailable = r.unavailable;
        return out;
    }
    std::string runtime_version() const override { return provision::kSherpaVersion; }
};

// ---------------------------------------------------------------------------------------------------- foreground

agent::RunContext capture_foreground_default() {
    agent::RunContext ctx;
#ifdef _WIN32
    HWND fw = GetForegroundWindow();
    if (!fw) return ctx;
    wchar_t title[256] = {};
    GetWindowTextW(fw, title, ARRAYSIZE(title));
    ctx.foreground_title = narrow(title);
    DWORD pid = 0;
    GetWindowThreadProcessId(fw, &pid);
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH];
        DWORD n = MAX_PATH;
        if (QueryFullProcessImageNameW(p, 0, path, &n))
            ctx.foreground_process = narrow(std::filesystem::path(path).filename().wstring());
        CloseHandle(p);
    }
#else
    const auto f = platform::foreground_window();
    ctx.foreground_title = f.title;
    ctx.foreground_process = f.process;
#endif
    return ctx;
}

Services make_default_services() {
    Services s;
    s.make_speech = [] { return std::make_unique<SpeechEngineBackend>(); };
    s.make_audio_source = [] { return std::make_unique<RecorderSource>(); };
    s.make_audio_sink = [] { return std::make_unique<PlayerSink>(); };
    s.make_provisioner = [] { return std::make_unique<ProvisionAdapter>(); };
    s.make_hotkeys = [] { return platform::make_hotkey_listener(); };
    s.make_typist = [](tools::Registry& r) { return dictation::make_typist(r); };
    s.make_provider = [](const std::string& provider, const std::string& base_url, const std::string& model,
                         const std::string& api_key) {
        return agent::make_provider(provider, base_url, model, api_key);
    };
    s.get_key = [](const std::string& provider) { return secrets::get_key(provider); };
    s.detect_hardware = [] { return detect_hardware(); };
    s.save_config = [](const Config& c) { return c.save(); };
    s.run_process = [](const std::vector<std::string>& argv, const platform::ProcessOptions& opts) {
        return platform::run_process(argv, opts);
    };
    s.capture_foreground = [] { return capture_foreground_default(); };
    s.save_audio = [](const std::vector<float>& samples, int rate) {
        write_wav16((app_dir() / L"last_clip.wav").wstring(), samples, rate);
    };
#ifdef _WIN32
    s.capture = tools::capture::windows_host();
#else
    s.capture = tools::capture::unix_host();
#endif
    return s;
}

Services& global_services() {
    static Services s = make_default_services();
    return s;
}

}  // namespace

Services& services() { return global_services(); }

void reset_services_for_tests() { global_services() = make_default_services(); }

void init_worker_thread() {
#ifdef _WIN32
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#endif
}

}  // namespace vc::core
