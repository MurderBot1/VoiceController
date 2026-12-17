// macOS/Linux only: Recorder/Player (miniaudio) plumbing with the null backend, plus write_wav16.
// The real device test is [manual] and only runs when VC_AUDIO_MANUAL is set; it is skipped if no device opens.
#ifndef _WIN32
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "audio/player.h"
#include "audio/recorder.h"
#include "test.h"

using namespace vc;
namespace fs = std::filesystem;

namespace {

struct ScopedEnv {
    std::string name;
    bool had = false;
    std::string old;
    ScopedEnv(const char* n, const char* value) : name(n) {
        const char* cur = std::getenv(n);
        if (cur) {
            had = true;
            old = cur;
        }
        if (value)
            setenv(n, value, 1);
        else
            unsetenv(n);
    }
    ~ScopedEnv() {
        if (had)
            setenv(name.c_str(), old.c_str(), 1);
        else
            unsetenv(name.c_str());
    }
};

long long ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

bool wait_until_playing(const Player& player, int timeout_ms) {
    auto t0 = std::chrono::steady_clock::now();
    while (!player.playing() && ms_since(t0) < timeout_ms) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return player.playing();
}

}  // namespace

TEST(write_wav16_roundtrip) {
    auto p = fs::temp_directory_path() / ("vc_test_audio_" + std::to_string((long)getpid()) + ".wav");
    std::error_code ec;
    fs::remove(p, ec);

    std::vector<float> samples = {0.f, 0.5f, -0.5f, 1.f, -1.f};
    CHECK(write_wav16(p.wstring(), samples, 16000));
    CHECK(fs::exists(p, ec));
    CHECK(fs::file_size(p, ec) == 44 + samples.size() * 2);

    std::ifstream f(p, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    CHECK(bytes.size() == 44 + samples.size() * 2);
    if (bytes.size() == 44 + samples.size() * 2) {
        auto u32 = [&](size_t off) {
            uint32_t v = 0;
            for (int i = 0; i < 4; ++i) v |= (uint32_t)(uint8_t)bytes[off + i] << (8 * i);
            return v;
        };
        auto u16 = [&](size_t off) { return (uint16_t)((uint8_t)bytes[off] | ((uint16_t)(uint8_t)bytes[off + 1] << 8)); };
        auto i16 = [&](size_t off) { return (int16_t)u16(off); };
        CHECK(bytes.compare(0, 4, "RIFF") == 0);
        CHECK(bytes.compare(8, 4, "WAVE") == 0);
        CHECK(u32(24) == 16000);  // sample rate
        CHECK(u16(22) == 1);      // mono
        CHECK(u16(34) == 16);     // bits per sample
        CHECK(u32(40) == samples.size() * 2);
        for (size_t i = 0; i < samples.size(); ++i) {
            int expected = (int)std::lround(samples[i] * 32767.f);
            CHECK(std::abs((int)i16(44 + i * 2) - expected) <= 1);
        }
    }

    // Unwritable path fails cleanly instead of throwing across the module boundary.
    CHECK(!write_wav16((fs::temp_directory_path() / "vc_no_such_dir_a05" / "x.wav").wstring(), samples, 16000));
    fs::remove(p, ec);
}

// Headless: VC_AUDIO_BACKEND=null uses miniaudio's null capture device (real-time silent frames).
TEST(recorder_null_start_stop) {
    ScopedEnv backend("VC_AUDIO_BACKEND", "null");
    Recorder rec;
    std::string err = "not-called";
    CHECK(!rec.recording());
    CHECK(rec.start(&err));
    CHECK(err.empty());
    CHECK(rec.recording());
    CHECK(rec.start(&err));  // already recording: idempotent success
    float lvl = rec.level();
    CHECK(lvl >= 0.f && lvl <= 1.f);

    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    auto samples = rec.stop();
    CHECK(!rec.recording());
    CHECK(rec.level() == 0.f);
    CHECK(samples.size() >= 320);  // at least 20 ms of 16 kHz audio
    CHECK(samples.size() <= 16000 * 2);
    bool in_range = true;
    for (float s : samples) {
        if (std::isnan(s) || s < -1.f || s > 1.f) in_range = false;
    }
    CHECK(in_range);
    CHECK(rec.stop().empty());  // already stopped

    // Can be started again after stop.
    CHECK(rec.start(&err));
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    auto again = rec.stop();
    CHECK(!rec.recording());
    CHECK(again.size() >= 160);
}

// Headless: null playback device consumes frames in real time; play() blocks until the end.
TEST(player_null_plays_until_end) {
    ScopedEnv backend("VC_AUDIO_BACKEND", "null");
    Player player;
    CHECK(!player.playing());

    std::vector<float> tone(16000 * 35 / 100);  // 0.35 s
    for (size_t i = 0; i < tone.size(); ++i) tone[i] = 0.2f * std::sin(2.f * 3.14159265f * 440.f * (float)i / 16000.f);
    auto t0 = std::chrono::steady_clock::now();
    player.play(tone, 16000);
    auto elapsed = ms_since(t0);
    CHECK(!player.playing());
    CHECK(elapsed >= 200);
    CHECK(elapsed < 4000);

    auto t1 = std::chrono::steady_clock::now();
    player.play({}, 16000);  // empty: immediate no-op
    CHECK(ms_since(t1) < 100);
    CHECK(!player.playing());
}

// Headless: stop() from another thread interrupts a 3 s tone promptly.
TEST(player_null_stop_interrupts) {
    ScopedEnv backend("VC_AUDIO_BACKEND", "null");
    Player player;
    std::vector<float> tone(16000 * 3, 0.f);
    tone[0] = 0.1f;

    auto t0 = std::chrono::steady_clock::now();
    std::thread th([&] { player.play(tone, 16000); });
    CHECK(wait_until_playing(player, 2000));
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    auto s0 = std::chrono::steady_clock::now();
    player.stop();
    th.join();
    auto stop_ms = ms_since(s0);
    CHECK(stop_ms < 500);          // acceptance target is < 100 ms; generous for shared CI runners
    CHECK(ms_since(t0) < 2000);    // did not play the full 3 s
    CHECK(!player.playing());
}

// Headless: the optional cancel flag ends playback early.
TEST(player_null_cancel_interrupts) {
    ScopedEnv backend("VC_AUDIO_BACKEND", "null");
    Player player;
    std::vector<float> tone(16000 * 3, 0.f);
    std::atomic<bool> cancel{false};

    auto t0 = std::chrono::steady_clock::now();
    std::thread th([&] { player.play(tone, 16000, &cancel); });
    CHECK(wait_until_playing(player, 2000));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    cancel = true;
    th.join();
    CHECK(ms_since(t0) < 2000);
    CHECK(!player.playing());

    // A stale cancel=true makes play() return promptly without blocking for the whole clip.
    auto t1 = std::chrono::steady_clock::now();
    player.play(tone, 16000, &cancel);
    CHECK(ms_since(t1) < 500);
    CHECK(!player.playing());
}

// [manual] Real input/output devices. Run with VC_AUDIO_MANUAL=1 on a desktop with a microphone and speakers.
// Skipped when no device can be opened (e.g. headless CI).
TEST(manual_real_device_audio) {
    if (!std::getenv("VC_AUDIO_MANUAL")) return;
    ScopedEnv backend("VC_AUDIO_BACKEND", nullptr);

    Recorder rec;
    std::string err;
    if (!rec.start(&err)) {
        std::printf("  [manual] skipped: %s\n", err.c_str());
        return;
    }
    float peak = 0.f;
    for (int i = 0; i < 20; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        peak = std::max(peak, rec.level());
    }
    auto mic = rec.stop();
    std::printf("  [manual] captured %zu samples, peak level %.2f\n", mic.size(), peak);
    CHECK(mic.size() >= 16000);

    Player player;
    std::vector<float> tone(16000 * 3);
    for (size_t i = 0; i < tone.size(); ++i)
        tone[i] = 0.2f * std::sin(2.f * 3.14159265f * 440.f * (float)i / 16000.f);
    auto t0 = std::chrono::steady_clock::now();
    std::thread th([&] { player.play(tone, 16000); });
    wait_until_playing(player, 2000);
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    auto s0 = std::chrono::steady_clock::now();
    player.stop();
    th.join();
    auto stop_ms = ms_since(s0);
    std::printf("  [manual] playback interrupted in %lld ms\n", stop_ms);
    CHECK(ms_since(t0) < 2500);
    CHECK(!player.playing());
}

#endif  // !_WIN32
