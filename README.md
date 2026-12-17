# VoiceController

Control your Windows PC with your voice. Hold a mouse side button, speak, release.

- Native **C++** app shipped as a **single `VoiceController.exe`** (~1 MB). Run it once and it installs itself
  (per-user, no admin), downloads the speech engine + models (~1 GB, verified), and walks you through setup.
- **Local** speech-to-text (Parakeet TDT 0.6B v3) and text-to-speech (Kokoro-82M). Nothing you say is uploaded.
- Hardware autodetect: NVIDIA (CUDA), AMD/Intel (DirectML) or CPU; each candidate is benchmarked once and the
  fastest is used.
- Bring your own AI: **Ollama** (local, with a built-in model downloader) or **Anthropic, OpenAI, Gemini, Groq,
  OpenRouter**, or any OpenAI-compatible endpoint. API keys are stored in Windows Credential Manager.
- 22 computer-control tools (apps, windows, volume/media, typing/hotkeys, web, clipboard/files, PowerShell) with
  safe / moderate / confirm safety tiers.
- Bottom-corner overlay HUD that never steals focus.
- **Auto-updates** from GitHub Releases (checksum verified, atomic swap with rollback).

## Install
Download `VoiceController.exe` from the [latest release](../../releases/latest) and run it.

## Build
```powershell
.\build.ps1          # Visual Studio 2022+/CMake; fetches nlohmann/json and the sherpa-onnx SDK automatically
.\build\Release\vc_tests.exe
```
See [IMPL.MD](IMPL.MD) for the design and what was built.

## macOS and Linux (early, CLI only)
The agent core (providers, tool loop, skills, history, config, HTTP, secrets) builds on macOS and Linux as
`voicecontroller_cli`, a console app: `--ask "<text>"`, `--tool list|<name> [json]`, `--detect`, `--version`.
There is no push-to-talk, speech, or HUD there yet. Build with `cmake -S . -B build && cmake --build build` (needs libcurl dev
headers) and run `build/vc_portable_tests`. See [docs/PORTING.md](docs/PORTING.md) for status and the plan.

## License
TBD
