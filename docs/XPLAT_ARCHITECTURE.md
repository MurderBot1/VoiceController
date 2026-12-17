# Cross-platform architecture and scope

Goal: VoiceController (today a Windows app) runs on **macOS and Linux with feature parity**, and the push-to-talk input is
**rebindable to any key or mouse button on every platform**.

## Scope

**In scope**
1. Push-to-talk rebinding: any keyboard key (with optional modifiers) or mouse button; several bindings allowed; capture UI; works on Windows, macOS, Linux.
2. macOS (arm64 + x86_64) and Linux (x86_64, aarch64) app with: global push-to-talk, microphone capture, local STT (Parakeet via sherpa-onnx), local TTS (Kokoro), HUD card stack, tray icon, Settings (General / Skills / Conversations, light/dark theme), first-run setup, confirm dialogs, multi-conversation agents, plugin tools, create-tool/skill, auto-update, autostart, packaging.
3. Tool parity on macOS/Linux: apps/windows, volume/media, typing/hotkeys/scroll, clipboard/files, web, lock screen, browser control.
4. CI that builds, tests and packages all three OSes and publishes release assets.

**Out of scope (for now):** Wayland-native global hooks without evdev access, App Store distribution, Windows-on-ARM, mobile.

## Decisions (fixed, do not relitigate)

| Topic | Decision |
|---|---|
| GUI on macOS/Linux | **Qt 6** (Widgets + custom-painted widgets). Windows keeps its native Win32/Direct2D UI. |
| Shared logic | New `src/core/` (`Assistant`) used by both front ends through the `Frontend` interface. |
| Audio on macOS/Linux | **miniaudio** (single header, vendored in `third_party/miniaudio/`). |
| Speech runtime | **sherpa-onnx v2.0.4** (same as Windows): static or dynamically-loaded pack per OS; Parakeet TDT 0.6B v3 int8 + Kokoro int8. |
| HTTP | libcurl on macOS/Linux (already in `vc_portable_core`). |
| Global input | macOS **CGEventTap**; Linux **X11 XInput2/XRecord** with **evdev** fallback (Wayland); Windows low-level hooks. |
| Packaging | macOS `.app` in a `.zip`/`.dmg`; Linux `AppImage` + `.tar.gz`. Release assets attached to the same GitHub release as the Windows exe. |
| Config | Same `config.json` schema everywhere; per-OS data dir (already implemented in `src/util`/`platform`). |

## Layers and directories

```
src/core/            portable assistant logic (Assistant, sessions, TTS queue)   -- all OSes
src/platform/        OS abstraction interfaces + per-OS implementations
   hotkey.h           (contract) Binding + HotkeyListener
   process.*          (done) child process runner
   sysinfo.*          (done)
src/audio/           Recorder/Player: Windows WASAPI/waveOut (existing) + recorder_miniaudio.cpp/player_miniaudio.cpp for non-Windows
src/speech/          SpeechEngine (sherpa-onnx): Windows (existing) + unix loader
src/mac/ src/linux/ src/posix/   platform code that must never compile on Windows (CMake excludes these dirs on Windows)
src/qt/              Qt 6 front end (macOS/Linux only)
src/tools/           tool implementations; per-OS variants in src/mac, src/linux (registered from builtin_unix.cpp)
cmake/modules/*.cmake  per-area CMake fragments, auto-included on non-Windows (see below)
third_party/         vendored single-header libs (miniaudio)
```

### Contracts (already in the repo; implement against them, do not change without telling the orchestrator)
* `src/platform/hotkey.h` - `Binding`, `HotkeyListener`, `make_hotkey_listener()`.
* `src/core/frontend.h` - `Frontend` interface implemented by each UI.
* `src/core/assistant.h` - `Assistant` public API.
* Existing classes reused unchanged by API: `Recorder`, `Player` (src/audio), `SpeechEngine` (src/speech), `tools::Registry`, `agent::*`, `Config`, `history`, `skills`, `plugins`.

### Binding key names (canonical, lower-case)
`a`-`z`, `0`-`9`, `f1`-`f24`, `space enter tab escape backspace capslock`, `left right up down home end pageup pagedown insert delete`,
`leftctrl rightctrl leftshift rightshift leftalt rightalt leftmeta rightmeta` (meta = Windows/Command/Super),
`numpad0`-`numpad9 numpadadd numpadsubtract numpadmultiply numpaddivide numpaddecimal numpadenter`,
`minus equals comma period slash backslash semicolon quote leftbracket rightbracket grave`, `printscreen scrolllock pause menu`.
Mouse: `left right middle x1 x2`. Serialised: `mouse:x1`, `key:f13`, `key:ctrl+shift+space`; lists joined with `|`.
Config: new `ptt_bindings` string (default `mouse:x1`); migrate old `ptt_button` (`xbutton1`->`mouse:x1`, `xbutton2`->`mouse:x2`, `both`->`mouse:x1|mouse:x2`) and keep `suppress_default_action` as the default for `Binding::suppress`.

## CMake convention (macOS/Linux)
Do not edit the top-level `CMakeLists.txt` for platform code. Add `cmake/modules/<area>.cmake`; it is included automatically on non-Windows and may
`list(APPEND VC_UNIX_SOURCES src/...)`, `list(APPEND VC_UNIX_LIBS ...)`, `list(APPEND VC_UNIX_DEFS ...)`, call `find_package`, and define extra targets
(e.g. `qt.cmake` defines the `voicecontroller` Qt executable). All `VC_UNIX_SOURCES` go into the static library `vc_unix_platform` (links `vc_portable_core`).
Windows sources are collected by `GLOB_RECURSE src/*.cpp` minus `src/(qt|mac|linux|posix)/` - put non-Windows-only files only in those directories.
Tests: add `tests/unix/*.cpp` (picked up by `cmake/modules/tests_unix.cmake`, owned by QA) or `tests/portable/*.cpp` (already built everywhere).

## Testing strategy (important: nobody can run macOS/Linux GUIs in the dev environment)
1. **Windows dev machine:** the Windows app must still build and `vc_tests` + `vc_portable_tests` must pass after every merge.
2. **CI (GitHub Actions)** `portable.yml` builds Linux + macOS (+ Windows portable targets) and runs headless tests. Agents verify their work by pushing to a **side branch** and watching CI.
3. **Headless tests** are mandatory for logic (Binding parsing, Assistant with a fake `Frontend`, provisioning URL selection, updater asset selection, tool argument building with a fake process runner).
4. **Manual QA** (human, on a real Mac/Linux desktop) covers GUI, global input, audio, permissions; each agent lists its manual steps in its PR notes and `docs/QA.md` (QA agent consolidates).
Never claim a GUI/audio/input feature "works" on macOS/Linux unless a human verified it; say "builds in CI, untested on hardware".

## Risks
macOS permissions (Accessibility, Input Monitoring, Microphone, Automation) and notarization; Wayland (no global hooks without evdev, limited always-on-top/window control); sherpa-onnx pack availability per OS/arch (check release assets); GPU: CoreML on Apple Silicon, CUDA on Linux NVIDIA; Qt deployment size.
