#pragma once
// Seams between core::Assistant and platform/OS services. The defaults wrap the existing platform classes
// (SpeechEngine, Recorder/Player, provision::*, detect_hardware, hotkey listener); headless tests replace them.
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "agent/runner.h"
#include "agent/types.h"
#include "app/config.h"
#include "dictation/dictation.h"
#include "hw/backend_select.h"
#include "hw/gpu_detect.h"
#include "platform/hotkey.h"
#include "platform/process.h"
#include "tools/capture_host.h"

namespace vc::core {

using ProgressFn = std::function<void(const std::string& what, double fraction)>;

struct SpeechInitResult {
    bool ok = false;
    Backend backend = Backend::Cpu;
    std::string error;
    bool needs_restart = false;  // a GPU backend failed after its DLLs were loaded; relaunch to try the next one
    std::vector<Backend> newly_failed;
};

// Speech-to-text + text-to-speech engine. Default implementation wraps vc::SpeechEngine.
class SpeechBackend {
public:
    virtual ~SpeechBackend() = default;
    virtual SpeechInitResult init(const std::vector<Backend>& chain, bool want_tts) = 0;
    virtual bool ready() const = 0;
    virtual bool tts_ready() const = 0;
    virtual Backend backend() const = 0;
    virtual std::string transcribe(const std::vector<float>& samples16k) = 0;
    virtual bool synthesize(const std::string& text, int speaker, float speed, std::vector<float>& out,
                            int& sample_rate) = 0;
};

// Microphone capture (16 kHz mono). Default implementation wraps vc::Recorder.
class AudioSource {
public:
    static constexpr int kSampleRate = 16000;
    virtual ~AudioSource() = default;
    virtual bool start(std::string* error) = 0;
    virtual std::vector<float> stop() = 0;
    virtual float level() const = 0;
    virtual bool recording() const = 0;
};

// Interruptible speaker playback; play() blocks until finished, stop() or `cancel`. Default wraps vc::Player.
class AudioSink {
public:
    virtual ~AudioSink() = default;
    virtual void play(const std::vector<float>& samples, int sample_rate, const std::atomic<bool>* cancel) = 0;
    virtual void stop() = 0;
    virtual bool playing() const = 0;
};

struct EnsureOutcome {
    bool ok = false;
    std::string error;
    std::vector<Backend> unavailable;
};

// Runtime pack + model provisioning. Default implementation wraps vc::provision::*.
class Provisioner {
public:
    virtual ~Provisioner() = default;
    virtual bool pack_installed(Backend b) = 0;
    virtual bool stt_installed() = 0;
    virtual bool tts_installed() = 0;
    virtual EnsureOutcome ensure_all(const std::vector<Backend>& chain, const ProgressFn& progress,
                                     const std::atomic<bool>* cancel, const std::atomic<bool>* skip_gpu) = 0;
    virtual std::string runtime_version() const = 0;  // provision::kSherpaVersion
};

// Callbacks the front end/OS host installs for actions Assistant cannot perform itself.
struct Host {
    std::function<void()> relaunch;         // restart the process (speech backend change / failed backend)
    std::function<void()> history_changed;  // a command finished: refresh the Conversations page
    std::function<void()> hook_failed;      // the global hotkey listener could not start (tray error icon)
    // First-run/repair download UI: show progress for `chain`, call done(ok, unavailable) when finished.
    std::function<void(const std::vector<Backend>& chain, std::function<void(bool, std::vector<Backend>)> done)>
        setup_progress;
    bool launched_for_update = false;  // show "Updated to v..." instead of the normal startup toast
};

struct Services {
    std::function<std::unique_ptr<SpeechBackend>()> make_speech;
    std::function<std::unique_ptr<AudioSource>()> make_audio_source;
    std::function<std::unique_ptr<AudioSink>()> make_audio_sink;
    std::function<std::unique_ptr<Provisioner>()> make_provisioner;
    std::function<std::unique_ptr<platform::HotkeyListener>()> make_hotkeys;
    std::function<std::unique_ptr<agent::Provider>(const std::string& provider, const std::string& base_url,
                                                   const std::string& model, const std::string& api_key)>
        make_provider;
    std::function<std::string(const std::string& provider)> get_key;
    std::function<HardwareInfo()> detect_hardware;
    std::function<bool(const Config&)> save_config;
    std::function<platform::ProcessResult(const std::vector<std::string>& argv, const platform::ProcessOptions& opts)>
        run_process;
    std::function<agent::RunContext()> capture_foreground;
    std::function<void(const std::vector<float>& samples, int sample_rate)> save_audio;  // debug_save_audio
    std::function<std::unique_ptr<dictation::Typist>(tools::Registry&)> make_typist;  // dictation
    tools::capture::Host capture;  // screenshots and screen recording (empty where not supported)
    Host host;
};

// Process-wide service table (one Assistant per process). Assistant snapshots it in its constructor.
Services& services();
void reset_services_for_tests();

// Per-thread platform init for worker threads (COM MTA on Windows; no-op elsewhere).
void init_worker_thread();

}  // namespace vc::core
