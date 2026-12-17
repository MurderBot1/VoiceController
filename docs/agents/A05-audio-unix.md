# A05 - audio-unix

**Mission:** microphone capture and speaker playback on macOS and Linux behind the **existing** `Recorder` and `Player` classes (`src/audio/recorder.h`, `player.h`), using miniaudio.

**Owns:** `third_party/miniaudio/*` (vendor `miniaudio.h` v0.11.x, MIT), `src/posix/recorder_miniaudio.cpp`, `src/posix/player_miniaudio.cpp`, `cmake/modules/audio.cmake`, `tests/unix/test_audio.cpp`.
**Do not touch:** `recorder.h`/`player.h` public API, the Windows `.cpp` files.

## Deliverables
1. `Recorder` (non-Windows): 16 kHz mono float capture from the default input device, same semantics as Windows: `start(&err)` returns false with a human message on failure (no device, permission denied), `stop()` returns the samples, `level()` smoothed 0..1 (same dB mapping as `recorder.cpp`), `recording()`. Use a miniaudio capture device with a data callback (convert any device format to 16 kHz mono f32 through miniaudio's converter).
2. `Player` (non-Windows): `play(samples, rate, cancel)` blocks until finished, `stop()` interrupts, `cancel` flag polled (see `player.h`), `playing()`. Thread-safe like the Windows version (stop from another thread).
3. `write_wav16` is already portable in `recorder.cpp`? If it is Windows-only code, provide the non-Windows definition in `recorder_miniaudio.cpp`.
4. CMake: `audio.cmake` adds the two sources, `MA_NO_*` defines to keep miniaudio small (no decoding/encoding/generation), links `pthread`/`dl`/`m` and on macOS `-framework CoreAudio -framework AudioToolbox -framework AudioUnit -framework CoreFoundation`; Linux uses the runtime backends (PulseAudio/ALSA/JACK are dlopen'd: no extra dev packages).
5. Tests (headless in CI): a null-device/loopback test using miniaudio's `ma_backend_null` to verify start/stop/level plumbing and `Player` cancel/stop timing; the real-device tests are `[manual]` and skipped when no device exists.

## Acceptance
* Builds on Linux and macOS in CI; Windows build unchanged.
* Manual QA (human): speak into the mic and watch `level()`; play a 3 s tone and interrupt it with `stop()` (< 100 ms). macOS: the first capture triggers the Microphone permission prompt; document the `NSMicrophoneUsageDescription` Info.plist key for A13.
