# VoiceController — Implementation Plan (`IMPL.MD`)

## 0. Implementation Status (as built)

All five phases are implemented. Deviations from the plan below, and why:

| Plan | As built |
|---|---|
| STT/TTS via ONNX Runtime + custom code | **sherpa-onnx v2.0.4 C API**, delay-loaded from a downloaded runtime *pack* (keeps the release a single ~1 MB exe). Parakeet TDT 0.6B v3 (int8) and Kokoro-82M (int8, v1.0). |
| GPU backend by vendor | The vendor decides the **candidates** (NVIDIA → CUDA, AMD/Intel → DirectML, always CPU). In auto mode each installed candidate is **benchmarked once in a child process** and a GPU is only preferred when it is clearly faster than CPU. Measured on an RX 7700 XT: DirectML 203 ms vs CPU 84 ms for a 2 s clip, so auto picks CPU there; a manual override is still available. |
| Runtime packs | CPU + CUDA packs come from the sherpa-onnx release; the DirectML pack is built by `.github/workflows/directml-pack.yml` and published as release `packs-v2.0.4`. |
| Failed backend → fall back in-process | A GPU backend that fails *after* its DLLs load triggers a silent relaunch on the next backend (DLLs cannot be swapped inside a process). A crash marker also blacklists a backend that hard-crashed. Failures are forgiven after an app update. |
| spdlog / Catch2 / ImGui | Small hand-written logger, test runner and Win32 dialogs (fewer dependencies, smaller exe). |
| Hover-to-keep HUD | The HUD is click-through (`WS_EX_TRANSPARENT`) so it can never intercept clicks; it does not pause on hover. |
| Voice confirmation | Confirm-tier actions use an Allow/Deny dialog (Deny default, 30 s timeout denies). |
| Releases | Every push to `main` builds, runs the tests, and publishes `v0.1.<run>` with `VoiceController.exe` + `.sha256`. |

Developer CLI modes: `--version`, `--detect`, `--provision`, `--selftest`, `--bench <backend>`, `--tool <name> [json]`, `--ask "<text>"`.

---

## 1. Project Overview

**VoiceController** is a lightweight, native **C++ Windows** background application, shipped as a **single `VoiceController.exe`**, that lets you control your computer with your voice:

1. **Push-to-Talk via Mouse Side Buttons**: Hold a configured mouse side button (`XButton1` / Back or `XButton2` / Forward) from anywhere to start listening. Release to process.
2. **Bottom-Corner Live Overlay**: A non-intrusive, always-on-top corner HUD showing listening status, mic level, transcript, the tool being executed, and the result, without stealing focus.
3. **Local Voice Engine (STT + TTS)**: Speech recognition and optional spoken replies run 100% locally, on whichever hardware backend the app auto-detects (NVIDIA, AMD, or CPU).
4. **Pluggable AI Agent with Tool Calling (Local or Cloud)**: Local models (Ollama, LM Studio, any OpenAI-compatible server) or bring-your-own-key cloud APIs (Anthropic, OpenAI, Gemini, Groq, OpenRouter, custom). The model calls structured computer-control tools.
5. **Self-contained & self-updating**: One exe, run once to set itself up, then keeps itself current from **GitHub Releases**.

No API keys are ever hardcoded or stored in plaintext config.

---

## 2. Distribution Model: Single EXE, Run-Once Setup, Auto-Update

### Single executable
- One statically linked `VoiceController.exe` (MSVC, static CRT `/MT`, x64). No installer, no side-by-side DLLs next to it, no Python/runtime prerequisites.
- Everything small is **embedded** in the exe as resources (icon, UI font subset, default config, tool schemas, CPU-only ONNX Runtime linked statically).
- Everything large is **downloaded on demand** into `%LOCALAPPDATA%\VoiceController\` (see "Run-once setup"). The exe itself stays small (~15–30 MB target).

### Run-once setup (first launch)
When launched and no install exists:
1. **Self-install**: copy itself to `%LOCALAPPDATA%\VoiceController\VoiceController.exe`, create a Start Menu shortcut, and (optionally, checkbox) a `HKCU\...\Run` autostart entry. No admin rights needed (per-user install).
2. **Hardware detection** (see §3) picks the backend.
3. **Backend pack download**: fetches only the runtime pack needed for the detected GPU (e.g., CUDA provider DLLs for NVIDIA) with progress UI, SHA-256 verified.
4. **Model download**: STT (Parakeet) and TTS (Kokoro) ONNX models from a pinned URL with SHA-256 verification, resumable.
5. **Setup wizard**: AI backend choice, API key / Ollama check, *Test Connection*, side-button and corner selection.
6. Marks `setup_completed` and relaunches from the installed location as a tray app.

Subsequent launches (from Start Menu / autostart) skip straight to the tray. Running the downloaded exe again just brings up the already-running instance (single-instance mutex).

### Auto-update via GitHub Releases
- Repo: `MurderBot1/VoiceController`. Each release publishes `VoiceController.exe` plus `VoiceController.exe.sha256` (and `version.json`).
- **Check**: on startup and every ~6 hours, `GET https://api.github.com/repos/MurderBot1/VoiceController/releases/latest` via WinHTTP (unauthenticated, ETag-cached to stay within rate limits). Compare `tag_name` (SemVer, `vMAJOR.MINOR.PATCH`) with the embedded version.
- **Download**: fetch the exe asset to `VoiceController.exe.new`, verify the SHA-256 against the published hash. Reject on mismatch, never run unverified code.
- **Swap** (a running exe can be renamed but not overwritten): rename `VoiceController.exe` → `VoiceController.exe.old`, move `.new` into place, relaunch with `--post-update`, which deletes `.old`. If anything fails, roll back by renaming `.old` back.
- **UX**: tray option *Auto-update: On / Notify only / Off*, "Check for updates now", and a HUD toast "Updated to vX.Y.Z". Updates are applied when idle (not mid-command).
- **Pre-release channel** toggle (optional): follows `prereleases` instead of `latest`.
- **Future hardening**: sign releases with Authenticode and/or a minisign key embedded in the exe so the hash file can't be the only trust root.

---

## 3. Hardware Autodetection & Voice-Backend Switching

The app picks the STT/TTS inference backend at setup and **re-checks on every launch** (so swapping GPUs or drivers just works), with a manual override in Settings.

### Detection
Enumerate adapters with **DXGI** (`IDXGIFactory6::EnumAdapterByGpuPreference`), reading `VendorId` and dedicated VRAM:

| VendorId | GPU | Preferred backend | Fallback chain |
|---|---|---|---|
| `0x10DE` | **NVIDIA** | ONNX Runtime **CUDA** EP (cuDNN/CUDA runtime pack downloaded on demand) | DirectML → CPU |
| `0x1002` | **AMD** | ONNX Runtime **DirectML** EP (DirectX 12) | CPU |
| `0x8086` | Intel (iGPU/Arc) | DirectML | CPU |
| none / WARP / old driver | — | **CPU** (ONNX Runtime CPU EP, int8 models) | — |

- Multi-GPU: prefer the discrete GPU with the most VRAM; skip the Microsoft Basic Render Driver / software adapters.
- NVIDIA extra check: `nvml`/driver version (via `nvcuda.dll` presence + `cuInit`) confirms a CUDA-capable driver before downloading the ~GB CUDA pack. If it fails, silently fall to DirectML.
- DirectML requires `DirectML.dll` (in-box on Windows 11 / recent Windows 10; otherwise downloaded into the backend pack).

### Safe switching
- At load, the chosen execution provider is **smoke-tested** with a short silent clip. If session creation or inference fails (driver bug, out of VRAM), the app falls to the next backend in the chain and remembers the failure so it doesn't retry every launch (re-tests after a driver/app update).
- Model variants per backend: fp16/fp32 for GPU providers, **int8 quantized** for CPU, all ONNX, loaded through one `SpeechBackend` interface so the rest of the app is backend-agnostic.
- The active backend is shown in Settings and the tray tooltip (e.g., "STT: Parakeet · DirectML (RX 7700 XT)").

---

## 4. Detected Local Environment (dev machine)

- **OS**: Windows 11 x64, 64 GB RAM
- **GPU**: AMD Radeon RX 7700 XT (12 GB) → exercises the **DirectML** path
- **Ollama** `0.40.22` installed with `qwen3.5:9b` and `huihui_ai/qwen3-abliterated:8b-v2`
- Test other backends via CI/VMs or a second machine: CPU (force via Settings override), NVIDIA (separate tester).

---

## 5. Model Selection

### A. Speech-to-Text
- **Primary**: **NVIDIA Parakeet TDT 0.6B v3** (ONNX; int8 for CPU, fp16 for GPU). Top open-source accuracy, no Whisper silence-hallucination loops. CC BY 4.0.
- **Optional multilingual fallback**: Whisper `large-v3-turbo` ONNX.
- **Runtime**: **sherpa-onnx C API** (offline transducer recognizer, built-in VAD) or ONNX Runtime directly with a small C++ mel-feature front-end. *Decision at Phase 2 spike*: use whichever cleanly supports CUDA + DirectML + CPU providers from one build.

### B. Text-to-Speech
- **Primary**: **Kokoro-82M** (Apache 2.0), via the sherpa-onnx TTS API (bundles the espeak-ng phonemizer) or ONNX Runtime + embedded espeak-ng. Faster than real time on CPU, GPU optional.
- Interruptible playback through WASAPI; barge-in on the next button press.

### C. Executing AI Backend (user-selectable)

| Backend | Type | Auth | Best For |
|---|---|---|---|
| **Ollama (Local)** | Local | None | Unlimited & $0, fully private |
| **Anthropic (Claude)** | Cloud | API key | Top multi-step tool calling |
| **OpenAI** | Cloud | API key | Fast structured tool calling |
| **Google Gemini** | Cloud | API key | Strong tool calling + no-card free tier |
| **Groq** *(OpenAI-compat preset)* | Cloud | API key | Ultra-low latency + no-card free tier |
| **OpenRouter** *(OpenAI-compat preset)* | Cloud | API key | One key, 100+ models incl. `:free` |
| **Custom OpenAI-Compatible** | Local/Cloud | Optional | LM Studio, llama.cpp, vLLM, Cerebras, etc. |

### D. Free-tier research summary
No hosted API is unlimited; only local models are truly $0 and unlimited. Best no-card free cloud options: Groq (~30 RPM / ~1,000 req/day), Gemini AI Studio (daily quotas; free-tier data may be used for training outside EU/UK/EEA), OpenRouter `:free` (~20 RPM / 50 req/day), Cerebras / Cloudflare Workers AI.

### E. Built-in local model downloader (Ollama)

| Tier | Tag | Download | Recommended Memory |
|---|---|---|---|
| **~8B** (default) | `qwen3:8b` / `qwen3.5:9b` | ~5–6.6 GB | 8–12 GB |
| **~30B** | `qwen3:30b` (MoE) | ~18–20 GB | 24–32 GB |
| **~70B** | `llama3.3:70b` | ~42 GB | 48–64 GB |
| **~120B** | `gpt-oss:120b` | ~65 GB | 80+ GB |

- Uses Ollama's `GET /api/tags`, streaming `POST /api/pull` (progress + cancel), `DELETE /api/delete`.
- **Hardware-fit badges** from the same DXGI/RAM probe as §3 (`Recommended` / `May run slow` / `Requires more memory`).
- **Zero-prerequisite Ollama**: not needed for cloud users. For local users: if running → ready; if installed → start `ollama serve` hidden; if missing → one-click install (download `OllamaSetup.exe` or `winget install -e --id Ollama.Ollama`), start it, then pull the chosen model.

---

## 6. Tech Stack (C++)

| Layer | Technology | Purpose |
|---|---|---|
| Language / build | **C++20**, MSVC (VS 2022+), **CMake** + **vcpkg** (static triplet `x64-windows-static`) | Single static exe |
| Overlay HUD | Win32 layered window (`WS_EX_LAYERED \| WS_EX_TOPMOST \| WS_EX_TOOLWINDOW \| WS_EX_NOACTIVATE \| WS_EX_TRANSPARENT`) rendered with **Direct2D + DirectWrite** | Per-pixel-alpha, GPU-light, never takes focus |
| Tray & dialogs | `Shell_NotifyIconW` tray icon; settings/wizard in **Dear ImGui** (Win32 + D3D11) or native Win32 dialogs | No Qt dependency, small binary |
| Mouse hook | `SetWindowsHookExW(WH_MOUSE_LL)` on a dedicated message-pump thread | Global side-button push-to-talk, optional event suppression |
| Audio capture/playback | **WASAPI** (shared mode, event-driven), 16 kHz mono resample | Low-latency mic capture + TTS playback |
| STT / TTS inference | **ONNX Runtime** (CPU static; CUDA / DirectML EPs loaded dynamically from backend pack) + **sherpa-onnx** | Local Parakeet + Kokoro |
| GPU detection | **DXGI** + `cuInit` probe | §3 |
| HTTP | **WinHTTP** (system TLS, proxy aware, streaming for `/api/pull` & SSE) | LLM providers, updates, downloads — no libcurl/OpenSSL bloat |
| JSON | **nlohmann/json** | Provider payloads, config |
| Secrets | **Windows Credential Manager** (`CredWriteW` / `CredReadW`) | API keys never on disk in plaintext |
| Windows automation | Win32 (`SendInput`, `EnumWindows`, `ShellExecuteEx`), **WASAPI endpoint volume** (`IAudioEndpointVolume`), media keys via `SendInput`, clipboard APIs, `CreateProcess` for PowerShell | Tool implementations |
| Hashing | **BCrypt** (`BCryptHash` SHA-256) | Update + model verification |
| Logging | **spdlog** (rotating file in `%LOCALAPPDATA%`) | Troubleshooting |
| Tests | **Catch2** | Schema conversion, agent loop with mock provider, tool safety |
| CI/CD | **GitHub Actions** (`windows-latest`) | Build, test, publish release + SHA-256 |

---

## 7. System Architecture & Data Flow

```text
[Hold Mouse Side Button (WH_MOUSE_LL)]
        │
        ▼
[WASAPI Recorder 16 kHz] ──► [HUD: "Listening..." + live level meter]
        │
   (Release Button)
        │
        ▼
[SpeechBackend (auto: CUDA | DirectML | CPU)]
   Parakeet STT ──► [HUD: transcript]
        │
        ▼
[LLM Provider: Ollama | OpenAI-compat | Anthropic | Gemini]
   │        ▲
   │        │ (tool results fed back)
   ▼        │
[Tool Router & Safety Guard] ──► [HUD: "Running: set_volume(30)"]
   │
   ├── Apps & Windows        ├── System / Volume / Media
   ├── Keyboard / Clipboard  ├── Browser & Web Search
   └── Files & Controlled Shell
        │
        ▼
[Final Response] ──► [HUD result, auto-hide 4s] + [Kokoro TTS if enabled]
```

### Threading model
- **UI thread**: Win32 message loop, tray, HUD rendering, settings. Never blocks on audio/inference/network.
- **Hook thread**: dedicated message pump for `WH_MOUSE_LL` (hook callback must return in <~100 ms or Windows drops it, so it only posts events to a queue).
- **Audio thread(s)**: WASAPI capture into a lock-free ring buffer, RMS levels posted to the UI.
- **Worker thread / thread pool**: STT → agent loop → tool execution → TTS. State updates are marshalled to the UI via `PostMessage`.
- **Updater thread**: background check/download; applies when the state machine is idle.

---

## 8. Planned Project Structure

```text
VoiceController/
├── IMPL.MD
├── README.md
├── CMakeLists.txt
├── CMakePresets.json
├── vcpkg.json                      # nlohmann-json, spdlog, catch2, imgui, sherpa-onnx / onnxruntime
├── .gitignore
├── .github/workflows/
│   ├── build.yml                   # CI: build + test on every push/PR
│   └── release.yml                 # On tag v*: build, hash, attach exe + .sha256 to the Release
├── resources/
│   ├── app.rc                      # icon, version info, manifest
│   ├── app.manifest                # per-monitor DPI, UTF-8, no UAC elevation
│   └── default_config.json
├── src/
│   ├── main.cpp                    # entry: single-instance mutex, --post-update, first-run routing
│   ├── app/
│   │   ├── app.{h,cpp}             # orchestrator / state machine
│   │   ├── config.{h,cpp}          # %LOCALAPPDATA%\VoiceController\config.json
│   │   ├── secrets.{h,cpp}        # Credential Manager wrapper
│   │   └── paths.{h,cpp}
│   ├── install/
│   │   ├── installer.{h,cpp}       # self-install, shortcuts, autostart
│   │   └── downloader.{h,cpp}      # resumable, SHA-256-verified WinHTTP downloads
│   ├── update/
│   │   └── updater.{h,cpp}         # GitHub Releases check, verify, swap, rollback
│   ├── hw/
│   │   ├── gpu_detect.{h,cpp}      # DXGI vendor/VRAM + CUDA probe
│   │   └── backend_select.{h,cpp}  # fallback chain + smoke test + remembered failures
│   ├── input/mouse_hook.{h,cpp}
│   ├── audio/{recorder,player}.{h,cpp}
│   ├── speech/
│   │   ├── speech_backend.h        # common interface
│   │   ├── stt.{h,cpp}             # Parakeet
│   │   └── tts.{h,cpp}             # Kokoro
│   ├── agent/
│   │   ├── runner.{h,cpp}          # provider-agnostic multi-step tool loop
│   │   ├── prompts.{h,cpp}
│   │   ├── memory.{h,cpp}
│   │   └── providers/
│   │       ├── provider.h          # normalized Message/ToolCall types
│   │       ├── ollama.{h,cpp}
│   │       ├── model_manager.{h,cpp}
│   │       ├── openai_compat.{h,cpp}
│   │       ├── anthropic.{h,cpp}
│   │       └── gemini.{h,cpp}
│   ├── tools/
│   │   ├── registry.{h,cpp}        # tool registration, JSON schemas, safety tiers
│   │   ├── apps.cpp  system.cpp  input_ctrl.cpp  web.cpp  files.cpp  shell.cpp
│   ├── net/http.{h,cpp}            # WinHTTP wrapper (sync, streaming, SSE)
│   └── ui/
│       ├── overlay.{h,cpp}        # Direct2D HUD
│       ├── tray.{h,cpp}
│       ├── setup_wizard.{h,cpp}
│       └── confirm.{h,cpp}
└── tests/
    ├── test_registry.cpp
    ├── test_agent.cpp              # mock provider
    ├── test_providers.cpp          # schema conversion for all 4 formats
    ├── test_backend_select.cpp     # fallback chain logic
    └── test_updater.cpp            # version compare, hash verify, rollback
```

---

## 9. Core Features & UX Details

### Push-to-Talk
- `XButton1`, `XButton2`, or both. Optional **event suppression** (swallow the click so Back/Forward isn't triggered). Short-tap guard (<200 ms ignored). Barge-in stops TTS and starts listening.

### Bottom-Corner Overlay HUD
- Bottom-right (or bottom-left) above the taskbar work area, DPI-aware, multi-monitor aware (follows the monitor of the foreground window or primary).
- **Focus-safe** via `WS_EX_NOACTIVATE` and `SW_SHOWNOACTIVATE`, so typing/hotkey tools act on your real active window.
- States: Listening (pulsing dot + level bars), Transcribing, Heard/Thinking (transcript), Running Tool (tool badge), Done (fades after 4 s), Error (longer hide).

### Computer Control Toolset (v1)

| Category | Tools | Safety Tier |
|---|---|---|
| Apps & Windows | `open_app`, `list_windows`, `focus_window`, `window_action`, `close_app` | Safe (`close_app`: Moderate) |
| System & Media | `get_volume`, `set_volume`, `toggle_mute`, `media_control`, `get_system_stats`, `lock_screen` | Safe (`lock_screen`: Confirm) |
| Input | `type_text`, `press_hotkey`, `scroll` | Safe |
| Web | `open_url`, `web_search` | Safe |
| Clipboard & Files | `get_clipboard`, `set_clipboard`, `search_files`, `read_file`, `write_note` | Safe |
| Shell | `run_powershell` | **Confirm** unless allowlisted read-only |

### Security
- No secrets in source/config/logs; keys live in Windows Credential Manager, scoped per provider.
- Settings states plainly: STT/TTS are always local; with a cloud provider only transcribed text and tool results leave the machine.
- 429 rate-limit errors surface on the HUD, with optional auto-fallback to local Ollama.
- **Update/download integrity**: HTTPS only, SHA-256 verified, atomic swap with rollback.

### Safety Guardrails
- Tiers: `safe` (run), `moderate` (run + HUD notice), `confirm` (compact confirmation prompt).
- Max 15 tool steps per command by default (`llm.max_tool_steps`, 1-30). Foreground window title/process injected into the prompt for "minimize this".

---

## 10. Phased Implementation Roadmap

### Phase 1 — Skeleton, Push-to-Talk & HUD
- CMake/vcpkg static build, resources, single-instance mutex, logging, config.
- `WH_MOUSE_LL` hook, WASAPI recorder + RMS meter, Direct2D no-focus HUD, tray icon.
- **Verify**: hold side button → HUD with live meter → release → clip captured; no focus loss, no browser Back.

### Phase 2 — Hardware Detection, STT & TTS
- DXGI/CUDA detection, backend selection, smoke tests, fallback chain.
- Parakeet STT and Kokoro TTS behind `SpeechBackend`; background preload.
- **Verify**: transcript < ~1 s on DirectML (this PC) and on forced CPU; backend shown in tray; forced-failure test falls back correctly.

### Phase 3 — Agent, Providers & Setup Wizard
- Tool registry + per-provider schema conversion; Ollama, OpenAI-compat, Anthropic, Gemini adapters (WinHTTP + SSE).
- Credential Manager secrets, Ollama model manager + hardware-fit, setup wizard with *Test Connection*.
- Agent loop with active-window context, rolling memory, rate-limit handling, step cap.
- **Verify**: spoken command → tool call → HUD shows execution + answer → TTS confirmation.

### Phase 4 — Computer-Control Tools & Confirmation UI
- Implement all v1 tools and `confirm` dialog.
- **Verify**: "Turn volume down to 30 percent", "Open Notepad and type hello world", "Search Google for weather in Seattle", "Pause my music", "What's on my clipboard?"

### Phase 5 — Self-Install, Auto-Update & Release Pipeline
- Run-once self-install, shortcuts, autostart, backend-pack/model downloader with resume + SHA-256.
- Updater against GitHub Releases with swap/rollback; `release.yml` produces `VoiceController.exe` + `.sha256` on `v*` tags.
- **Verify**: fresh Windows profile: run exe once → fully set up; publish `v0.0.2` → installed `v0.0.1` updates itself; corrupted-hash and mid-swap-failure rollback tests.

### Phase 6 — Polish & Hardening
- Tray settings (button, corner, model, TTS voice, backend override, update channel), clean shutdown, crash logging, Authenticode / minisign signing.

---

## 11. Configuration Schema (`%LOCALAPPDATA%\VoiceController\config.json`)

*(API keys are never stored here; they live in Windows Credential Manager.)*

```json
{
  "setup_completed": false,
  "push_to_talk": { "button": "xbutton1", "suppress_default_action": true, "min_hold_ms": 200 },
  "overlay": { "corner": "bottom_right", "auto_hide_seconds": 4.0, "opacity": 0.92 },
  "hardware": {
    "backend_override": "auto",
    "last_detected": { "vendor": "amd", "adapter": "AMD Radeon RX 7700 XT", "backend": "directml" },
    "failed_backends": []
  },
  "stt": { "engine": "parakeet-tdt-0.6b-v3", "language": "en" },
  "tts": { "enabled": true, "engine": "kokoro-82m", "voice": "af_heart", "speed": 1.05 },
  "llm": {
    "provider": "ollama",
    "base_url": "http://localhost:11434",
    "model": "qwen3.5:9b",
    "max_tool_steps": 15,
    "fallback_to_local": false
  },
  "update": { "mode": "auto", "channel": "stable", "last_check": null },
  "safety": { "require_confirmation_for": ["confirm"] }
}
```

Backend values: `auto | cuda | directml | cpu`.

---

## 12. Known Risks / Open Decisions
- **Single exe vs GPU runtimes**: CUDA provider DLLs (~GB with cuDNN) and optionally `DirectML.dll` cannot be statically linked into one exe, so they are downloaded as on-demand backend packs. The exe itself remains the only thing the user ships/installs.
- **sherpa-onnx vs raw ONNX Runtime**: confirm at the Phase 2 spike that one build supports CUDA + DirectML + CPU and Parakeet v3 + Kokoro; otherwise use raw ONNX Runtime with custom feature extraction.
- **Hook reliability**: `WH_MOUSE_LL` can be silently removed if the callback is slow; keep it trivial and add a watchdog re-install.
- **SmartScreen**: unsigned exes trigger warnings; code signing is planned in Phase 6.
- **Model licensing**: Parakeet is CC BY 4.0 (attribution in About/README); Kokoro is Apache 2.0.

---

## 13. UI v2: themes, skills, HUD monitor

- **Custom-drawn UI** (Direct2D/DirectWrite, `src/ui/theme.*`): cards, flat inputs, switch toggles, owner-drawn buttons. Settings, the confirm dialog and the first-run setup window share it.
- **Theme:** System (follows Windows), Light or Dark; switchable live in Settings, saved as `theme` in config.json. Title bars and popup menus follow it.
- **Skills page** (`src/agent/skills.*`, stored in `skills.json`): list, create, edit, delete and switch skills on/off. Enabled skills are appended to the assistant's system prompt. The only built-in skill is **Create skill**, which gives the assistant a `create_skill` tool (hidden from the model while the skill is switched off) so you can say "create a skill that...".
- **HUD monitor:** the HUD appears on the main monitor by default; Settings > HUD monitor can switch it to follow the active window's monitor (`overlay.monitor` = `primary` | `active`).
- **Dictation** (`src/dictation/`, `push_to_talk.dictation_bindings`, unset by default): a second hold-to-talk binding that transcribes locally and types the text into the focused window, with no agent, history or transcript logging. Cleanup covers spacing, capitals at line starts and spoken "new line" / "new paragraph" (literal after "a", "the"...). Nothing is typed if the focused window changed while transcribing or a password field has focus (Windows: edit style + UI Automation; macOS: secure input + AXSecureTextField; Linux: not detected). Windows types line breaks as Shift+Enter; macOS/Linux use the `type_text` tool. The command binding wins a clash, and Settings warns about it.
  - Formatting commands (`dictation::Format`): quotes, parentheses and Markdown bold / italics / code are paired; "toggle bullets" / "numbers" / "boxes" switch `- `, `1. ` or `- [ ] ` items on, one per dictation and per "new line". Nothing stays on after the button is released: open marks are closed, and only the fact that the cursor is after a list is remembered (same window), so the next dictation goes below it.
- **Pause** (`Config::paused`, tray "Pause listening"): no binding is registered, so the buttons behave normally; a recording in progress is dropped and speech stops. Timers, reminders and routines still run. Survives restarts and updates.

### Sidebar + Conversations (UI v2.1)
The settings window now has a left sidebar with **Settings**, **Skills** and **Conversations** (plus the System/Light/Dark switch at its bottom). Every voice command is recorded to `conversations.json` (transcript, each tool step with its result, final answer or error, duration, provider/model; newest 200 kept, local only). The Conversations page lists them (green/red status dot) and shows the selected one in full; it refreshes live when a command finishes, and has "Clear history".

### Multi-conversation HUD
- The HUD is a **stack of cards**: one per conversation, plus short-lived toasts and the live "Listening" card. Cards persist until you click the **x** in their top-right corner, or after **one hour** of inactivity (then the conversation is torn down).
- Every message starts its **own agent** (own context), so several run at once. Pressing record while no card is selected starts a new conversation.
- **Reply:** click a card (it gets an accent outline and "Selected - hold the record button to reply"), then hold the record button; the recording continues that conversation's agent. Click the card again to deselect. A card that is still working can't be replied to.
- Speech is serialised (one answer is spoken at a time, never while you are recording) and confirmation prompts are shown one at a time.
- Dev builds only: `VoiceController.exe --say "text"` submits typed text to the running app (replies to the selected card), used for automated end-to-end tests.

### Plugin tools, Create tool skill, macOS/Linux core (UI v3)
- **Plugin tools** (`src/tools/plugins.*`, spec in `docs/PLUGIN_TOOLS.md`): JSON manifests in `<app data>/tools/` are loaded at startup into the tool registry. A tool is either `command` (argv per OS under `windows`/`macos`/`linux`/`default`, no shell, `{{param}}` fills one argv element) or `script` (python/node/pwsh, args as JSON on stdin + `VC_ARG_*`). Default tier is **confirm**. Examples in `examples/tools/`.
- **Create tool skill:** second built-in skill; gives the assistant `create_tool` (confirm tier, always saved as confirm, hot-reloads) and `delete_tool`. Verified with a local model: "create a tool called host_name..." produced a working cross-OS `hostname` tool.
- **Registry** is thread-safe and keeps replaced tools alive, so reloading plugins cannot invalidate a tool that another conversation is running.
- **macOS / Linux:** `vc_portable_core` + `voicecontroller_cli` (agent, providers, skills, history, plugin tools, portable built-in tools, libcurl HTTP) build and pass tests on Linux, macOS and Windows in CI (`portable.yml`). No GUI, push-to-talk, audio, speech or installer there yet; see `docs/PORTING.md`.

### Memory and routines
- **Memory** (`src/agent/memory.*`, `memory.json`): `remember` / `list_memories` / `forget`. Facts go into the system prompt and are editable in Settings > Memory. Secret-looking text (passwords, keys, tokens, card numbers) is refused. `remember` asks for confirmation unless the user's own words asked for it; `forget` is confirm tier.
- **Routines** (`src/agent/routines.*`, `routines.json`): `save_routine` (create/edit, confirm) / `list_routines` / `run_routine` / `delete_routine` (confirm). Every step goes through the same tier gate as a direct call (`src/tools/invoke.*`); a declined step stops the routine. Optional triggers (daily time, app starting; checked every 10 s while the app runs) run safe-tier steps only, never keyboard/mouse input.
### MCP client
`src/tools/mcp*.{h,cpp}` + `src/platform/pipe_process.*`, user docs in `docs/MCP.md`. Servers from `<app data>/mcp.json` (`mcpServers`) over stdio or Streamable HTTP connect on background threads and register tools as `mcp__<server>__<tool>` (source `mcp`, confirm tier unless the server entry says otherwise). Speaks the stateless 2026-07-28 revision and falls back to `initialize` for older servers. Results are labelled as untrusted data. Portable (all OSes, app and CLI).

### Browser tools (Windows UI Automation)
`src/tools/browser.cpp`: six tools that drive the user's real browser (Chrome, Edge, Firefox, Brave, Opera, Vivaldi...) with no extension or debug port: `browser_snapshot` (numbered visible links/buttons/text boxes/checkboxes of the page, plus title and URL), `browser_click`, `browser_type`, `browser_navigate`, `browser_get_text`, `browser_tabs`. All are moderate tier (shown on the HUD card). Safety: click/type/tabs refuse to act if a different browser window is in front than the one snapshotted; password fields are never typed into; navigate allows only http/https. Click/type by text take a snapshot automatically. Verified against an isolated Edge window (throwaway profile): click, type (page received input events), checkbox, navigate, get_text, tabs, link click.

### Screen reading (Windows)
`src/tools/screen.cpp` + `screen_text.*`: `read_screen` (foreground window, or a monitor; Windows' built-in OCR; rows of `x,y: text` in physical virtual-screen pixels, optional `find`) and `look_at_screen` (same text plus a PNG/JPEG, long edge <= 1568 px, attached to the tool message). Every adapter carries `Message::images` (Anthropic: inside `tool_result`; OpenAI-compatible and Ollama: a user message after the tool results; Gemini: inside `functionResponse.parts` on Gemini 3, sibling `inlineData` parts before it). Pictures go to a cloud model only with `send_screenshots_to_cloud` (Settings > Privacy, off by default); loopback Ollama/custom servers get them regardless (Ollama cloud models count as cloud). Text-only models (Ollama `/api/show`, or a server rejecting the request) fall back to the OCR text. Screen results are not written to the log or conversation history. Capture is tested against a window the test creates.
### Screen recording and screenshots (Windows)
Built in; no other program is started (the `screenshot` / `snipping tool` aliases of `open_app` are gone). `capture_win.*`: Windows.Graphics.Capture of a monitor (default: the active window's), a named monitor, a window or a dragged region (clipped to one monitor) to H.264/AAC MP4 (Media Foundation, 30 fps, at most 4096x2304) or PNG (WIC, clipboard on request). System audio (WASAPI loopback) is on unless "without sound"; the microphone only when asked. Files go to `Videos\VoiceController` / `Pictures\VoiceController`, timestamped, never overwriting. While recording, an indicator with a Stop button (`capture_ui_win.cpp`) is shown and, like the HUD, excluded from the picture. Limits: 30 minutes without a duration, 2 hours with one, 500 MB free disk. The file is finished on quit, update, sign-out and errors (not if the process is killed).

`capture_command.*` (portable) recognises the spoken commands locally, so no AI is needed and "screen record then do ..." / "screenshot then do ..." is deterministic: the actions run through the normal agent and tiers and the recording stops when they end, fail or are cancelled. "Stop recording" ends a recording; a bare "stop" cancels running conversations as before and ends a recording only when nothing else is running ("stop everything" does both). Other phrasings reach the model, which has `screenshot`, `screen_record` (both moderate, so unattended routines skip them), `stop_recording` and `open_last_capture`.

### File and system tools (Windows only)

Built-in tools use code inside the app, never a helper program (`tests/test_no_external_programs.cpp` enforces this): zips are miniz (`zip_archive.*`; never overwrites, rejects path traversal, links, duplicate names and zip bombs; `.zip` only), Store apps are found through the shell's Apps folder.
- **Files** (`src/tools/file_ops.*`, `file_manage.cpp`): `create_folder`, `move_files`, `copy_files`, `rename_file`, `zip_files`, `unzip_file` (bsdtar from System32), `open_path`, `delete_to_recycle_bin`, `organize_folder`. Nothing overwrites. Windows/Program Files are not written to; drive roots and user folders cannot be moved or deleted. Deleting aborts if the shell would delete permanently. Confirmation: delete, applying an organise, moves/copies of more than one file or a folder, opening or creating runnable files.
- **System** (`device_tools.cpp`, `process_tools.cpp`, `timers.*`): brightness (DDC/CI, WMI over COM for laptop panels), Wi-Fi/Bluetooth (WinRT radios), audio output switch and per-app volume, dark mode, power, process list/end, timers/reminders (see below), winget search/list/install/update (the WinGet COM API, `winget_win.cpp`; no winget.exe. An unpackaged process needs `Microsoft.Management.Deployment.winmd` beside its exe, so the exe embeds it and writes it there on first use). Confirmation: end process, power, radio off, install/update.
- Switching the default audio device uses the undocumented `IPolicyConfig` COM interface (no public API exists); the result is read back and reported as an error if it did not take.

### Timers and reminders (Windows)
`src/tools/timer_logic.*` (portable: clock/date parsing, repeats, what is due) and `timers.*` (thread, `<app data>/timers.json`). `set_timer` takes a delay or a local clock time (`at`, `on`) and an optional `repeat` (hourly, daily, weekdays, weekly, interval); `list_timers`, `cancel_timer`, `snooze_timer`. Nothing goes off until `Assistant::start()`; anything more than a minute overdue (app closed, PC asleep) is reported once, together, as missed, and repeating reminders move to their next time. An alert is its own HUD card (`Card::sticky`, stays until closed) with a chime, read aloud when voice feedback is on; closing the card or saying "stop" silences it. A card that is on screen is not restored after a restart.

### Desktop app control (Windows UI Automation)
`src/tools/app_control.cpp` (helpers shared with the browser tools in `src/tools/uia_common.*`, decisions in `app_logic.h`): `app_snapshot`, `app_click` (click/double/right, by number, name or x,y), `app_drag`, `app_type`, `app_get_text`, `wait_for_window`. Actions are refused unless the snapshotted window is still in front, and always for elevated windows, VoiceController's own windows and password fields. `app_click`/`app_drag`/`app_type` are confirm tier with auto-approval for harmless targets; delete/send/install-style controls (English labels), a dialog's Yes/OK about such things, unnamed coordinate targets, Enter outside search boxes, typing into terminals and replacing large text ask first.

**Bringing a window forward:** `force_foreground` sends no keys when the window is already in front (or comes forward without them), and never a bare Alt press and release: that opens menu mode in apps with a menu bar, and text typed next goes to the menu instead of the text box.
### Window placement and layouts (Windows only)
`src/tools/window_layouts.*` (pure logic in `window_layout_logic.h`): `list_monitors`, `move_window` (monitor, half, quarter, centre, maximized), `save_layout`, `apply_layout`, `list_layouts`, `delete_layout` (confirm). Layouts are stored in `<app data>/layouts.json` as fractions of each monitor's work area; windows are matched by program, then title. Minimized windows are not saved, and applying a layout starts no programs. `apply_layout` is safe tier, so triggered routines can run it.
### Teach by doing (Windows)
"Watch what I do" (`start_watching` / `stop_watching`, `src/tools/teach_win.cpp`) records clicks, typing and shortcuts as `ui_step` routine steps (`src/agent/teach.*`, portable and tested with synthetic events). Low-level hooks exist only between start and stop (3 minute limit) under an always-on-top indicator with Done / Discard buttons; injected input, elevated windows and VoiceController's own windows are ignored. Characters are never read from the keyboard: typed text is the difference in the focused field's UI Automation value, password fields are never read, and pasted, terminal and secret-looking text is dropped. Nothing is logged or sent to the model; a local review window saves only on Save. `ui_step` (`app_control.cpp`) finds the control by program, role and exact name and then goes through `app_click` / `app_type`, so the same guards and approvals apply; a failed step stops the routine, and taught steps never run unattended. Not recorded: scrolling, drags, the Win key on its own, unnamed controls.

**Long runs and stopping:** default 15 tool rounds (max 30; a stored old default of 5 is migrated once). Saying "stop" / "cancel" while a conversation is running cancels all of them; closing a card cancels that one. Tools can poll `tools::cancel_requested()`.

### Per-request tool selection
`src/tools/selector.*` (portable): only the tool groups a request points at are sent to the model (local keyword match, the previous turn's groups for follow-ups, the active browser window). `open_app`, `open_url`, `web_search`, `window_action`, plugin tools and unknown tools are always sent; more than 8 MCP tools are sent per server by name. The model reaches anything else with `load_tools` (handled in the agent loop; up to two such rounds are free of the step limit). Tiers and confirmations are unchanged. `llm.select_tools: false` in config.json sends everything. A new built-in tool should be added to a group in `selector.cpp` (otherwise it is always sent).
### Developer tools (all OSes)
`src/tools/dev_tools.cpp` + `dev_projects.*`, `dev_git.*`, `dev_github.*`: registered project folders (`<app data>/dev_projects.json`), `open_project`, `git_status` / `git_log` / `git_pull` (confirm), `ci_status`, `run_project_command` (configured build/test argv, confirm, no shell). Git is the statically linked libgit2 (pinned in `cmake/libgit2.cmake`): it runs no hooks, external filters, merge drivers, credential helpers or ssh program, and `git status` writes nothing. `git_pull` is fast-forward only, never discards local changes, and refuses updates that need a content filter (LFS), sparse checkouts and a `core.worktree` elsewhere. HTTPS only (GitHub SSH remotes are fetched over HTTPS). `ci_status` calls the GitHub REST API with the app's HTTP client. An optional GitHub token (Settings, Privacy card; `voicecontroller_cli --set-github-token`) is kept in the secret store as `github` and only ever sent to github.com.

### Desktop control on macOS and Linux
`src/posix/desktop_tools.cpp`, `app_control_unix.cpp` and `teach_unix.cpp` carry the same tool names, schemas, tiers and guards as the Windows apps / input / layout / app-control / teach tools, over one interface (`src/posix/desktop.h`): `src/mac/desktop_mac.mm` (Accessibility API, CoreGraphics, AppKit) and `src/linux/desktop_linux.cpp` (X11 EWMH / XTest / XInput2, AT-SPI over D-Bus, the RemoteDesktop portal for keys on Wayland). No wmctrl, xdotool, wtype, ydotool, kdotool or AppleScript. Wayland does not let a program move, minimize or close other programs' native windows, click at screen positions in them or watch input, so those report a clear error there. Keep the guards in step with `app_control.cpp`.

### macOS / Linux app parity
- **Settings:** a Tools page (built-in, plugin and MCP tools; delete a plugin tool; reload) and, on the Privacy card, "Send screenshot images to cloud AI" and the GitHub token. The detected GPU is passed to Settings (local model fit badges). Saving says "Settings saved" and restarts when the speech engine changed.
- **Active window** (`src/posix/foreground.h`): CoreGraphics + Accessibility on macOS, `_NET_ACTIVE_WINDOW` on X11, nothing for native Wayland windows. It feeds the agent's context, dictation's "did the focus move" check and "HUD on the active window's monitor". Dictated line breaks are Shift+Enter.
- **API keys** use the Security framework and libsecret directly (no `security` / `secret-tool`), with the same attributes as before, so stored keys are still found.
- **App behaviour:** timer cards stay until closed; a downloaded update waits while Settings is open; SIGTERM/SIGINT/SIGHUP quit through the event loop (a recording is finished); the AppImage relaunches itself and adds an application menu entry; local builds do not register at login; the confirm dialog opens bottom right.
- **PATH:** an app started from Finder or a login entry gets the Homebrew, `/usr/local/bin`, `~/.local/bin` and `~/.cargo/bin` folders, for developer tools, plugins and MCP servers. VS Code is found in `/Applications` without its `code` command.
- **Differences:** Ollama is not installed for you (only started); on Linux a password field is recognised only where accessibility (AT-SPI) reports it.

---

**Keyboard input guard:** `type_text` / `press_hotkey` follow the `app_click` / `app_type` rules (`judge_text` / `judge_hotkey` in `src/tools/app_logic.h`, wrapper `src/tools/input_guard.h`): they are confirm tier with auto-approval, ask for terminals, submitting Enter, Delete outside text and risky buttons/dialogs, and refuse password fields. Linux only knows the front program (not the focused control), so Enter and Delete always ask there. All synthetic input on Windows carries `win_hotkey::kReplayMarker`, so the hotkey hooks ignore it.

### File tools on macOS and Linux
The same `file_manage.cpp`, unpacker (libarchive, `archive.*`) and zip writer (miniz) are built on all three systems; `src/posix/file_ops_posix.cpp` holds the path rules for macOS/Linux (system folders, the user's own top folders, mount points, anything that runs: by extension or by the executable bit, autostart folders and shell start-up files). `delete_to_recycle_bin` uses the Trash (NSFileManager / GIO; never a permanent delete), `open_path` NSWorkspace / GIO, and the clipboard NSPasteboard or the X server directly (Wayland still needs wl-clipboard). Unpacking keeps the executable bit, and on macOS the download quarantine mark. The speech runtime downloads are unpacked by the same code (`Options::make_links`, relative targets without `..` only), so no system `tar` is used.

### Screen capture and screen reading on macOS / Linux
Same tools, schemas and tiers as Windows (`screenshot`, `screen_record`, `stop_recording`, `open_last_capture`,
`read_screen`, `look_at_screen`) and the same spoken "screen record ... then do ..." handling. Shared half:
`src/posix/capture_unix.cpp`; Qt indicator, region overlay and clipboard: `src/qt/capture_ui.cpp`.
* macOS: ScreenCaptureKit, AVAssetWriter (H.264/AAC MP4), ImageIO, Vision. Needs Screen Recording permission; screen
  capture needs macOS 12.3, system sound 13. The app's own windows are kept out of monitor/region captures.
* Linux X11: XShm/XGetImage, XRandR, XComposite (covered windows), PulseAudio/PipeWire monitor for system sound. No
  system encoder or OCR can be relied on, so minih264 + vo-aacenc + minimp4 and Tesseract (English only, model embedded)
  are compiled in. X11 cannot keep the indicator or HUD cards out of a capture.
* Linux Wayland: the XDG Screenshot and ScreenCast portals (libpipewire loaded at run time). The desktop's dialog picks
  what is captured, so monitor/window names cannot be honoured, and a region cannot be recorded (only screenshot).

### System tools on macOS / Linux
Timers (`timer_tools.cpp`, shared with Windows), `list_processes` / `end_process` (/proc, libproc), and the device tools: logic in `src/posix/system_tools.cpp` (same names, schemas and tiers as Windows), OS calls in `src/linux/system_linux.cpp` + `pulse_linux.cpp` and `src/mac/system_mac.mm`. No helper programs (wpctl, pactl, amixer, playerctl, loginctl, osascript volume and pmset are gone). Linux: PulseAudio protocol (libpulse loaded at run time; `libpulse-dev` to build), logind, NetworkManager, BlueZ, MPRIS, GSettings, DDC/CI over /dev/i2c. macOS: CoreAudio, CoreWLAN, IOKit, Apple events; screen lock, appearance, brightness and Bluetooth power use private system frameworks looked up at run time. Not available: per-app volume and hibernate on macOS, switching dark mode outside GNOME/Cinnamon on Linux, winget. Shutdown and restart wait 15 s for "cancel"; quitting the app drops a pending one.

## 14. Cross-platform release (macOS / Linux + Windows rebinding) — as built

The cross-platform work (agents A01–A15) is merged on top of the Windows feature set. Summary of what was added:

* **Rebindable push-to-talk on all three OSes.** Portable `Binding` type (`src/platform/hotkey.h/.cpp`,
  `src/platform/binding_matcher.*`) with canonical key names, aliases, mouse buttons (`mouse:left|right|middle|x1|x2`),
  optional modifiers, list serialisation (`a|b`), user-facing `describe()` and risky-binding warnings. Config gains
  `push_to_talk.bindings` (default `mouse:x1`) and migrates legacy `button` (`xbutton1`→`mouse:x1`, `xbutton2`→`mouse:x2`,
  `both`→`mouse:x1|mouse:x2`); legacy `button` is still written once for older builds. Up to 3 bindings with capture UI
  in both Settings windows (Windows `src/ui/settings.cpp` A03; Qt `src/qt/binding_capture.*` A10 + `settings_window.*`),
  chip add/remove/reset, "Block default action while held" (`suppress`), warnings for plain left/right click, typing keys
  with suppression, duplicates and Escape. Backends: Windows low-level mouse+keyboard hooks (`src/input/win_hotkey.*`,
  A02); macOS CGEventTap + Accessibility/Input Monitoring helpers (`src/mac/hotkey_mac.mm`, `permissions_mac.mm`, A07);
  Linux X11 XInput2/XGrab with evdev fallback for Wayland (`src/linux/hotkey_x11/evdev/linux.cpp`, udev rule in
  `packaging/linux/99-voicecontroller.rules`, A08). `VC_HOTKEY_BACKEND=x11|evdev` overrides backend selection;
  `VC_EVDEV_SUPPRESS=1` opts into uinput suppression on evdev.
* **Shared assistant core.** `src/core/assistant.*` + `src/core/services.*` extracted from the Win32 `App` (A04); the
  Windows app and the Qt app both implement `core::Frontend` (contracts in `src/platform/hotkey.h`, `src/core/frontend.h`,
  `src/core/assistant.h`). Multi-conversation sessions, reply targeting, dismiss/TTS-stop, confirm serialisation, 1 h
  expiry, history recording, provisioning/backend/speech init and hotkey ownership are shared.
* **Qt 6 desktop app for macOS/Linux** (`src/qt/`, A09/A10, target `voicecontroller`): frameless click-through HUD card
  stack (with `LayerShellQt` on Wayland when available, `NSWindow` helper in `src/mac/hud_mac.mm` on macOS), tray icon
  and menu, confirm dialog (Deny default, 30 s timeout, serialised), first-run setup progress dialog, Settings window
  with General / Skills / Conversations pages, live theme preview and auto/light/dark themes, provider/model/Ollama
  controls, binding capture and permission banner, single-instance handshake and `--say`/`--show-hud`/`--show-confirm`/
  `--bench`/`--version` modes.
* **Unix platform layer** (auto-included `cmake/modules/*.cmake`, A05–A14): miniaudio recorder/player
  (`src/posix/recorder_miniaudio.cpp`, `player_miniaudio.cpp`); sherpa-onnx runtime packs loaded via `dlopen` with
  provisioning, SHA-256 verification, tar extraction and hardware detection/plan including CoreML (`src/posix/
  speech_engine_unix.cpp`, `provision_unix.cpp`, `gpu_detect_unix.cpp`); full built-in tool set with Windows-identical
  names/schemas/tiers (`src/tools/builtin_unix.cpp`, `src/posix/tools_unix_common.*`, `src/mac/tools_mac.mm`,
  `src/linux/tools_linux.cpp`) and six browser tools via macOS Accessibility or Linux AT-SPI2 + XTest fallbacks
  (`src/mac/browser_mac.mm`, `src/linux/browser_linux.cpp`, `src/posix/browser_common.*`); updater asset selection by
  OS/arch (`src/platform/update_assets.cpp`), self-update for Linux AppImage and macOS `.app`, autostart entries and
  `flock`+socket single instance (`src/posix/installer_unix.cpp`, `single_instance_unix.cpp`, `self_update_unix.cpp`).
* **Packaging and CI**: `packaging/macos/make_app.sh` (+ `Info.plist.in`, `entitlements.plist`) builds
  `VoiceController-macos-<arch>.zip`/`.dmg`; `packaging/linux/make_appimage.sh` builds
  `VoiceController-linux-<arch>.AppImage`/`.tar.gz`; `release.yml` publishes them with `SHA256SUMS` alongside
  `VoiceController.exe` without blocking the Windows release (`docs/PACKAGING.md`). `.github/workflows/unix-app.yml`
  builds/tests/packages the Qt app on Linux x86_64/aarch64 and macOS arm64/x86_64; `portable.yml` builds/tests the CLI
  and portable/unix tests on Linux (under Xvfb), macOS and Windows, runs the fake-provider CLI E2E on Linux/macOS and
  validates `--tool list`.
* **Tests/docs**: `vc_tests` (Windows-only integration incl. `tests/core/test_assistant.cpp` with fake frontend,
  provider, speech, audio, hotkeys), `vc_portable_tests` (Binding, matcher, updater assets, config migration, provider
  formats, plugins, core agent loop), `vc_unix_tests` + module targets (`tests/unix/*`, Qt offscreen tests incl. the
  binding capture UI), and the documentation set: `docs/QA.md` (status matrix + manual QA scripts per OS),
  `docs/PORTING.md` (platform status and gaps), `docs/PACKAGING.md`, `docs/PLUGIN_TOOLS.md` (OS notes),
  `docs/RELEASE_READINESS.md` (one-page readiness), `docs/XPLAT_ARCHITECTURE.md` (design).

**Verification status (honest):** Windows behaviour is covered by the existing `vc_tests`/`vc_portable_tests` and the
manual steps recorded above; the new Windows rebinding hook/UI (A02/A03) has headless tests but still needs the WN1
manual check on the dev machine. On macOS and Linux CI proves compilation, headless logic tests, Qt offscreen widget
tests and packaged `--version` smoke tests; **no real GUI, audio device, global hook, browser, tray, login autostart or
self-update has been exercised on macOS/Linux hardware**, and no CI job downloads the speech pack/models (`voicecontroller_cli`
has no Unix `--selftest`/`--provision` yet). See `docs/QA.md` for the per-cell status (`verified-by-test` /
`verified-by-human` / `builds-only` / `n/a`) and the manual QA scripts required before claiming macOS/Linux parity.
