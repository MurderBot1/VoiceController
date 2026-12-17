#include "audio/player.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cmath>

namespace vc {

void Player::play(const std::vector<float>& samples, int rate, const std::atomic<bool>* cancel) {
    if (samples.empty()) return;
    std::vector<int16_t> pcm(samples.size());
    for (size_t i = 0; i < samples.size(); ++i)
        pcm[i] = (int16_t)std::clamp((int)std::lround(samples[i] * 32767.f), -32768, 32767);

    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = 1;
    fmt.nSamplesPerSec = rate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 2;
    fmt.nAvgBytesPerSec = rate * 2;

    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HWAVEOUT h = nullptr;
    if (waveOutOpen(&h, WAVE_MAPPER, &fmt, (DWORD_PTR)ev, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        CloseHandle(ev);
        return;
    }
    WAVEHDR hdr{};
    hdr.lpData = reinterpret_cast<LPSTR>(pcm.data());
    hdr.dwBufferLength = (DWORD)(pcm.size() * 2);
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = false;
        wave_out_ = h;
        done_event_ = ev;
        playing_ = true;
    }
    waveOutPrepareHeader(h, &hdr, sizeof(hdr));
    waveOutWrite(h, &hdr, sizeof(hdr));
    while (!(hdr.dwFlags & WHDR_DONE) && !stop_.load() && !(cancel && cancel->load())) WaitForSingleObject(ev, 100);
    {
        std::lock_guard<std::mutex> lk(mu_);
        waveOutReset(h);
        wave_out_ = nullptr;
    }
    waveOutUnprepareHeader(h, &hdr, sizeof(hdr));
    waveOutClose(h);
    CloseHandle(ev);
    playing_ = false;
}

void Player::stop() {
    stop_ = true;
    std::lock_guard<std::mutex> lk(mu_);
    if (wave_out_) waveOutReset((HWAVEOUT)wave_out_);
    if (done_event_) SetEvent((HANDLE)done_event_);
}

}  // namespace vc
