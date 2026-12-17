#pragma once
#include <atomic>
#include <mutex>
#include <vector>

namespace vc {

// Interruptible mono audio playback (waveOut). play() blocks until finished or stop() is called.
class Player {
public:
    void play(const std::vector<float>& samples, int sample_rate);
    void stop();
    bool playing() const { return playing_.load(); }

private:
    std::mutex mu_;
    void* wave_out_ = nullptr;
    void* done_event_ = nullptr;
    std::atomic<bool> playing_{false};
    std::atomic<bool> stop_{false};
};

}  // namespace vc
