// macOS/Linux Recorder implementation using miniaudio (Windows uses WASAPI in src/audio/recorder.cpp).
#define MINIAUDIO_IMPLEMENTATION
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#include "../../third_party/miniaudio/miniaudio.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "audio/recorder.h"

namespace vc {
namespace {

// Test hook: VC_AUDIO_BACKEND=null forces miniaudio's deterministic null backend (headless tests/CI).
const ma_backend* audio_backends(ma_uint32* count) {
    const char* env = std::getenv("VC_AUDIO_BACKEND");
    if (env && std::strcmp(env, "null") == 0) {
        static const ma_backend null_only[] = {ma_backend_null};
        *count = 1;
        return null_only;
    }
#if defined(__APPLE__)
    static const ma_backend mac_backends[] = {ma_backend_coreaudio};
    *count = 1;
    return mac_backends;
#else
    // Linux: PulseAudio first, then ALSA, then JACK. All are loaded at runtime (dlopen), no dev packages needed.
    static const ma_backend linux_backends[] = {ma_backend_pulseaudio, ma_backend_alsa, ma_backend_jack};
    *count = 3;
    return linux_backends;
#endif
}

std::string recorder_error(ma_result result) {
    if (result == MA_NO_DEVICE) return "No microphone found";
    if (result == MA_ACCESS_DENIED) return "Cannot open microphone (microphone access denied)";
    if (result == MA_NO_BACKEND || result == MA_BACKEND_NOT_ENABLED) return "Audio subsystem unavailable";
    if (result == MA_FAILED_TO_OPEN_BACKEND_DEVICE) return "Cannot open microphone (is it in use by another app?)";
    return "Cannot open microphone (is microphone access allowed?)";
}

struct CaptureCtx {
    std::mutex* mu;
    std::vector<float>* samples;
    std::atomic<float>* level;
    float smooth = 0.f;
};

// miniaudio converts the device format/rate/channels to 16 kHz mono f32 before calling this.
void capture_callback(ma_device* device, void* output, const void* input, ma_uint32 frame_count) {
    (void)output;
    auto* ctx = static_cast<CaptureCtx*>(device->pUserData);
    if (!ctx || !input || frame_count == 0) return;
    const float* in = static_cast<const float*>(input);

    double sum = 0.0;
    for (ma_uint32 i = 0; i < frame_count; ++i) {
        const double s = (double)in[i];
        sum += s * s;
    }
    // Same dB mapping and smoothing as the Windows implementation (src/audio/recorder.cpp).
    float rms = (float)std::sqrt(sum / frame_count);
    float db = rms > 1e-6f ? 20.f * std::log10(rms) : -120.f;
    float target = std::clamp((db + 55.f) / 45.f, 0.f, 1.f);
    ctx->smooth = target > ctx->smooth ? target : ctx->smooth * 0.85f + target * 0.15f;
    ctx->level->store(ctx->smooth);

    std::lock_guard<std::mutex> lk(*ctx->mu);
    ctx->samples->insert(ctx->samples->end(), in, in + frame_count);
}

// Allocation stored in Recorder::stop_event_ to wake the capture thread from stop().
struct RecorderWait {
    std::mutex m;
    std::condition_variable cv;
    bool stopping = false;
};

}  // namespace

bool Recorder::start(std::string* error) {
    if (recording_) return true;
    stop_ = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        samples_.clear();
    }
    level_ = 0.f;
    auto* wait = new RecorderWait();
    stop_event_ = wait;
    std::promise<std::string> ready;
    auto fut = ready.get_future();
    thread_ = std::thread([this, &ready] { run(&ready); });
    std::string err = fut.get();
    if (!err.empty()) {
        if (thread_.joinable()) thread_.join();
        delete wait;
        stop_event_ = nullptr;
        if (error) *error = err;
        return false;
    }
    recording_ = true;
    return true;
}

std::vector<float> Recorder::stop() {
    if (!recording_ && !thread_.joinable()) return {};
    stop_ = true;
    if (stop_event_) {
        auto* wait = static_cast<RecorderWait*>(stop_event_);
        {
            std::lock_guard<std::mutex> lk(wait->m);
            wait->stopping = true;
        }
        wait->cv.notify_all();
    }
    if (thread_.joinable()) thread_.join();
    if (stop_event_) {
        delete static_cast<RecorderWait*>(stop_event_);
        stop_event_ = nullptr;
    }
    recording_ = false;
    level_ = 0.f;
    std::lock_guard<std::mutex> lk(mu_);
    return std::move(samples_);
}

void Recorder::run(void* promise_ptr) {
    auto* promise = static_cast<std::promise<std::string>*>(promise_ptr);
    bool promised = false;
    auto fail = [&](const std::string& m) {
        if (!promised) {
            promise->set_value(m);
            promised = true;
        }
    };

    ma_device_config cfg = ma_device_config_init(ma_device_type_capture);
    cfg.capture.format = ma_format_f32;
    cfg.capture.channels = 1;
    cfg.capture.pDeviceID = nullptr;
    cfg.sampleRate = (ma_uint32)kSampleRate;
    cfg.dataCallback = capture_callback;

    CaptureCtx ctx{&mu_, &samples_, &level_};
    cfg.pUserData = &ctx;

    ma_uint32 backend_count = 0;
    const ma_backend* backends = audio_backends(&backend_count);
    ma_device device;
    ma_result result = ma_device_init_ex(backends, backend_count, nullptr, &cfg, &device);
    if (result != MA_SUCCESS) {
        fail(recorder_error(result));
        return;
    }
    result = ma_device_start(&device);
    if (result != MA_SUCCESS) {
        ma_device_uninit(&device);
        fail(recorder_error(result));
        return;
    }
    fail("");  // success: unblocks start()

    if (auto* wait = static_cast<RecorderWait*>(stop_event_)) {
        std::unique_lock<std::mutex> lk(wait->m);
        wait->cv.wait(lk, [&] { return wait->stopping || stop_.load(); });
    } else {
        while (!stop_.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    ma_device_stop(&device);
    ma_device_uninit(&device);
}

bool write_wav16(const std::wstring& path, const std::vector<float>& samples, int rate) {
    try {
        std::ofstream f(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
        if (!f) return false;
        uint32_t data_bytes = (uint32_t)(samples.size() * 2);
        auto w32 = [&](uint32_t v) { f.write((const char*)&v, 4); };
        auto w16 = [&](uint16_t v) { f.write((const char*)&v, 2); };
        f.write("RIFF", 4);
        w32(36 + data_bytes);
        f.write("WAVEfmt ", 8);
        w32(16);
        w16(1);
        w16(1);
        w32((uint32_t)rate);
        w32((uint32_t)rate * 2);
        w16(2);
        w16(16);
        f.write("data", 4);
        w32(data_bytes);
        for (float s : samples) {
            int16_t v = (int16_t)std::clamp((int)std::lround(s * 32767.f), -32768, 32767);
            f.write((const char*)&v, 2);
        }
        return (bool)f;
    } catch (...) {
        return false;
    }
}

}  // namespace vc
