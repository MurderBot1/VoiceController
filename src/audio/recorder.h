#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vc {

// WASAPI shared-mode microphone capture, converted by Windows to 16 kHz mono.
class Recorder {
public:
    ~Recorder() { stop(); }
    bool start(std::string* error = nullptr);
    // Stops capture and returns the audio as float samples in [-1, 1] at 16 kHz mono.
    std::vector<float> stop();
    float level() const { return level_.load(); }  // smoothed 0..1 meter value
    bool recording() const { return recording_.load(); }
    static constexpr int kSampleRate = 16000;

private:
    void run(void* ready_promise);
    std::thread thread_;
    std::atomic<bool> recording_{false};
    std::atomic<bool> stop_{false};
    std::atomic<float> level_{0.f};
    std::mutex mu_;
    std::vector<float> samples_;
    void* stop_event_ = nullptr;
};

bool write_wav16(const std::wstring& path, const std::vector<float>& samples, int sample_rate);

}  // namespace vc
