// macOS/Linux Player implementation using miniaudio (Windows uses waveOut in src/audio/player.cpp).
// The miniaudio implementation lives in recorder_miniaudio.cpp; this file only includes the declarations.
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "../../third_party/miniaudio/miniaudio.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#include "audio/player.h"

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
    static const ma_backend linux_backends[] = {ma_backend_pulseaudio, ma_backend_alsa, ma_backend_jack};
    *count = 3;
    return linux_backends;
#endif
}

struct PlaybackCtx {
    std::vector<float> samples;
    std::atomic<size_t> pos{0};
    std::atomic<bool> finished{false};
    std::mutex m;
    std::condition_variable cv;
};

// Called on miniaudio's playback thread with mono f32 frames at the requested sample rate.
void playback_callback(ma_device* device, void* output, const void* input, ma_uint32 frame_count) {
    (void)input;
    auto* ctx = static_cast<PlaybackCtx*>(device->pUserData);
    if (!ctx || !output) return;
    float* out = static_cast<float*>(output);

    const size_t total = ctx->samples.size();
    size_t pos = ctx->pos.load(std::memory_order_relaxed);
    size_t copy = 0;
    if (pos < total) {
        copy = total - pos;
        if (copy > frame_count) copy = frame_count;
        std::memcpy(out, ctx->samples.data() + pos, copy * sizeof(float));
        pos += copy;
        ctx->pos.store(pos, std::memory_order_relaxed);
    }
    if (copy < frame_count) std::memset(out + copy, 0, (frame_count - copy) * sizeof(float));

    if (pos >= total && !ctx->finished.exchange(true)) {
        std::lock_guard<std::mutex> lk(ctx->m);
        ctx->cv.notify_all();
    }
}

}  // namespace

void Player::play(const std::vector<float>& samples, int sample_rate, const std::atomic<bool>* cancel) {
    if (samples.empty()) return;
    if (sample_rate <= 0) sample_rate = 44100;

    PlaybackCtx ctx;
    ctx.samples = samples;

    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 1;
    cfg.playback.pDeviceID = nullptr;
    cfg.sampleRate = (ma_uint32)sample_rate;
    cfg.dataCallback = playback_callback;
    cfg.pUserData = &ctx;

    ma_uint32 backend_count = 0;
    const ma_backend* backends = audio_backends(&backend_count);
    ma_device device;
    if (ma_device_init_ex(backends, backend_count, nullptr, &cfg, &device) != MA_SUCCESS) return;

    bool started = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = false;
        wave_out_ = &device;
        done_event_ = &ctx;
        playing_ = true;
        started = ma_device_start(&device) == MA_SUCCESS;
        if (!started) {
            wave_out_ = nullptr;
            done_event_ = nullptr;
            playing_ = false;
        }
    }
    if (!started) {
        ma_device_uninit(&device);
        return;
    }

    {
        std::unique_lock<std::mutex> lk(ctx.m);
        while (!ctx.finished.load() && !stop_.load() && !(cancel && cancel->load())) {
            ctx.cv.wait_for(lk, std::chrono::milliseconds(10));
        }
    }

    ma_device_stop(&device);
    {
        std::lock_guard<std::mutex> lk(mu_);
        wave_out_ = nullptr;
        done_event_ = nullptr;
    }
    ma_device_uninit(&device);
    playing_ = false;
}

void Player::stop() {
    stop_ = true;
    std::lock_guard<std::mutex> lk(mu_);
    if (wave_out_) ma_device_stop(static_cast<ma_device*>(wave_out_));
    if (done_event_) {
        auto* ctx = static_cast<PlaybackCtx*>(done_event_);
        {
            std::lock_guard<std::mutex> lk2(ctx->m);
        }
        ctx->cv.notify_all();
    }
}

}  // namespace vc
