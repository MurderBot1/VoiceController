# A06 - speech-unix

**Mission:** run the local STT/TTS engine (`SpeechEngine`, `src/speech/speech_engine.*`) on macOS and Linux: runtime packs, library loading, model provisioning, hardware detection and backend selection (CPU / CoreML / CUDA).

**Owns:** `src/posix/speech_engine_unix.cpp` (or `#ifdef` sections in `speech_engine.cpp` - prefer a new file), `src/posix/provision_unix.cpp`, `src/posix/gpu_detect_unix.cpp`, `src/hw/backend_select.*` (add `CoreML`), `src/install/provision.h` (additive only), `cmake/modules/speech.cmake`, `tests/unix/test_provision.cpp`.
**Do not touch:** Windows pack handling in `provision.cpp` except to share pure helpers; `Assistant`.

## Deliverables
1. **Pack availability research** (first task, write findings in your report): which sherpa-onnx v2.0.4 release assets exist for `osx-arm64`, `osx-x86_64` (or `osx-universal2`), `linux-x64`, `linux-aarch64`, static vs shared, CUDA packs for Linux, and whether the macOS build includes the CoreML provider. Use `gh api repos/k2-fsa/sherpa-onnx/releases/tags/v2.0.4`. If a needed pack does not exist, add a workflow `.github/workflows/unix-packs.yml` (manual trigger) that builds it from source and publishes it to release `packs-v2.0.4` like `directml-pack.yml` does.
2. **Linking/loading:** no delay-load on POSIX. Choose and implement one: (a) link the static sherpa-onnx libs into the app (simplest, CPU only), or (b) `dlopen` the pack's `libsherpa-onnx-c-api` and bind the ~15 C-API functions the engine uses via a small function-pointer table (needed for downloadable GPU packs). Recommended: (b) so GPU packs stay optional; keep one code path in `SpeechEngine`.
3. `provision_unix.cpp`: per-OS/arch pack URL selection (pure function, unit tested), download + SHA-256 verify (reuse `net/http` + `net/hash`), extract with the system `tar` (bz2/zip), models identical to Windows (same URLs, same `.installed` markers), data under the per-OS data dir (`app_dir()`). Expose the same `provision::` API (`pack_installed`, `install_pack`, `install_stt`, `install_tts`, `ensure_all`).
4. `gpu_detect_unix.cpp`: `detect_hardware()` for Linux (NVIDIA via `/proc/driver/nvidia`, `nvidia-smi`, `dlopen(libcuda.so.1)`+`cuInit`; AMD/Intel via `/sys/class/drm`; RAM from `/proc/meminfo`) and macOS (Apple Silicon vs Intel, unified memory via `sysctl hw.memsize`). Add `Backend::CoreML` (provider string `coreml`) chosen for Apple Silicon; keep the "measure, then prefer GPU only if clearly faster than CPU" logic (`order_by_bench`) and the child-process benchmark (`--bench`) working on POSIX through `platform::run_process`.
5. Tests: URL/arch selection, backend plan per hardware fixture, pack marker logic in a temp dir, `plan_backends` with CoreML.

## Acceptance
* `--selftest`-equivalent in `voicecontroller_cli` on Linux CI: provision the CPU pack + models (cache them in CI), synthesise a phrase and transcribe it; assert the transcript contains key words. This is the one place CI downloads ~800 MB (use `actions/cache`).
* macOS CPU path must also pass in CI (macos-latest is arm64). CoreML/CUDA are manual QA.
