# Porting VoiceController to macOS and Linux

Status: **milestone 1 of several**. The platform-independent core builds, passes tests and runs as a console
app on Windows, macOS and Linux. The voice-assistant experience (hold a button, talk, see the HUD, hear the
answer) exists **only on Windows** today.

## What works now

| Area | Windows app | macOS / Linux `voicecontroller_cli` |
|---|---|---|
| LLM providers (Ollama, OpenAI-compatible, Anthropic, Gemini), tool loop, skills, history | yes | yes (same code) |
| Config (`config.json`, same schema) | yes | yes |
| HTTP, streaming, resumable download | WinHTTP | libcurl |
| SHA-256 | BCrypt | built-in portable implementation (`net/sha256_portable.cpp`) |
| API key storage | Credential Manager | macOS Keychain (`security`), Linux `secret-tool` (libsecret); falls back to a 0600 file in the data dir |
| Data directory | `%LOCALAPPDATA%\VoiceController` | `~/Library/Application Support/VoiceController`, or `$XDG_DATA_HOME`/`~/.local/share/VoiceController` (override: `VC_DATA_DIR`) |
| Built-in tools | full set (volume, windows, hotkeys, ...) | `open_url`, `web_search`, `open_app`, `get_system_stats`, `get_clipboard`, `set_clipboard`, `read_file`, `search_files`, `write_note`, `run_shell` (confirm tier), `create_skill` |
| Child processes | `platform::run_process` | `platform::run_process` (fork/exec, no shell) |
| Push-to-talk, microphone, speech-to-text, TTS, HUD, settings, tray, installer, auto-update | yes | **no** |

The portable tools are written but only partly exercised on real desktops: CI runs headless, so `open_url`,
`open_app`, and the clipboard tools are checked only for argument validation. Treat them as unverified until someone
runs them on a real macOS/Linux desktop. Windows-only tools with no portable equivalent yet: window list/focus/close,
volume/mute/media keys, `type_text`, `press_hotkey`, `scroll`, `lock_screen`.

## Layout

- `vc_portable_core` (CMake): everything listed in `VC_PORTABLE_SOURCES` in `CMakeLists.txt`. The same target builds on
  Windows (not in `all`) so the portable path can be tested on the main dev machine:
  `cmake --build build --config Release --target voicecontroller_cli vc_portable_tests`.
- Platform splits use a separate file where the implementations differ completely (`src/net/http.cpp` WinHTTP vs
  `src/portable/http_curl.cpp`) and `#ifdef _WIN32` inside a file where only a few lines differ (`util.cpp`,
  `model_manager.cpp`).
- `src/main_cli.cpp` is the console app; env overrides: `VC_PROVIDER`, `VC_MODEL`, `VC_BASE_URL`, `VC_API_KEY`.
- CI: `.github/workflows/portable.yml` (never publishes; releases stay in `release.yml`).

## What remains, with a recommendation for each

1. **Global push-to-talk hook.** Windows uses `SetWindowsHookEx` on mouse side buttons.
   - macOS: a `CGEventTap` (Quartz). It needs the user to grant Accessibility and Input Monitoring permission; guide
     them in a first-run screen. The same API can swallow the event to suppress back/forward.
   - Linux: X11 can use XInput2 raw events plus `XGrabButton`. Wayland has no global hooks by design: read `/dev/input`
     through `libevdev` (needs the `input` group or a udev rule) or use the `GlobalShortcuts` XDG portal (keyboard
     chords only, no mouse buttons). Recommend: evdev first, with a documented fallback to a keyboard chord via the portal.
   - Put it behind an `input::PushToTalk` interface with start/stop callbacks so the app logic stays shared.
2. **Audio capture and playback.** Windows uses WASAPI.
   - Use **miniaudio** (single header, no runtime dependency) for capture and playback on all three OSes. It wraps
     CoreAudio, PulseAudio/PipeWire (via ALSA/Pulse backends) and WASAPI, so it could eventually replace the Windows code.
   - Keep the existing linear resampler for the 16 kHz STT input.
3. **Speech (STT/TTS).** The engine is sherpa-onnx, which ships macOS and Linux builds with the same C API. Port step: fetch
   the platform-specific sherpa archive in CMake and delay-load nothing (Windows-only trick). Models and the Kokoro
   voice are already cross-platform. Recommend CPU first (works everywhere), then CoreML/Metal on macOS and CUDA on Linux.
4. **HUD and settings UI.** Today these are Direct2D and custom-drawn Win32 windows, which cannot be ported directly.
   - Recommend **Qt 6 (QML)** for one shared UI on all three OSes: it supports frameless always-on-top translucent windows,
     system tray icons and per-monitor DPI. The cost is the LGPL dynamic-linking obligation and ~20 MB of libraries.
   - Lighter alternative for the HUD only: a per-OS native overlay (AppKit `NSPanel`, GTK4 layer-shell on Wayland) if
     size matters more than shared code. The settings pages are the bulk of `ui/settings.cpp`; plan to rewrite, not port.
5. **GPU backends.** `hw/gpu_detect.cpp` uses DXGI and the CUDA/DirectML runtimes. Replace with: macOS - Metal/CoreML via
   sherpa-onnx's CoreML execution provider (Apple GPUs and the Neural Engine, detection via `sysctl`/IOKit); Linux - CUDA
   when `libcuda.so` loads and `cuInit` succeeds (same check as Windows), otherwise CPU. DirectML has no equivalent; ROCm
   can be added later. `plan_backends` / `order_by_bench` are already portable.
6. **Installer and auto-update.** The Windows updater swaps a single exe. Recommend: macOS - a signed and notarised `.app` in a
   `.dmg` (updates via **Sparkle**); Linux - an **AppImage** (self-update with `appimageupdate`) plus a `.deb`/Flatpak when
   there is demand. Keep checking GitHub Releases for the version number and checksums; only the swap step differs.
7. **Packaging and release.** Add per-OS release jobs once 3-5 land. Until then CI publishes only the CLI as a workflow
   artifact. macOS needs an Apple Developer ID certificate and notarisation; Linux needs no signing but should build on the
   oldest supported glibc (use a `ubuntu-22.04` runner or a manylinux-style container).
8. **More portable tools.** Volume (`osascript`/`wpctl`/`pactl`), media keys (`playerctl`/`osascript`), window management
   (AppleScript/System Events on macOS, `wmctrl`/`xdotool` on X11), typing and hotkeys (`osascript` or `xdotool`/`ydotool`).
   Each is a few lines through `platform::run_process`; add them to `src/tools/portable_tools.cpp` with the same names and
   schemas as the Windows tools.

## Known limitations of this milestone

- The secret fallback file is plaintext protected by file mode only (see `src/app/secrets_file.h`).
- On macOS `security add-generic-password -w <key>` exposes the key in the process list for a moment.
- On Windows, `voicecontroller_cli` receives arguments in the ANSI code page; use macOS/Linux or ASCII for `--ask`.
- Windows-only CI steps build `vc_portable_core` with WinHTTP/Credential Manager, not libcurl, so libcurl is exercised on
  Linux and macOS only.
