#pragma once
#include <atomic>
#include <mutex>
#include <vector>

namespace vc {

// Interruptible mono audio playback (waveOut). play() blocks until finished or stop() is called.
class Player {
public:
    // `cancel` (optional) is polled while playing: set it to true to end playback early (stop() also wakes the wait).
    void play(const std::vector<float>& samples, int sample_rate, const std::atomic<bool>* cancel = nullptr);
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
