# VoiceController

Control your computer with your voice. Hold a push-to-talk button, speak, release.

- Native **C++20** app on **Windows** (single `VoiceController.exe`, ~1 MB) and **macOS / Linux** (Qt 6 desktop app
  packaged as a `.app`/`.zip`/`.dmg` or `AppImage`/`.tar.gz`).
- **Local** speech-to-text (Parakeet TDT 0.6B v3 via sherpa-onnx) and text-to-speech (Kokoro-82M). Nothing you say is
  uploaded by the speech engine.
- **Dictation:** bind a second button in Settings, hold it and speak, and the text is typed where your cursor is (no AI involved). Spoken commands: "new line", "new paragraph", "open quote" / "end quote", "open parenthesis" / "close parenthesis", and, writing Markdown, "toggle bold", "toggle italics", "toggle code", "toggle bullets", "toggle numbers" and "toggle boxes" (checkboxes). Toggles last until you let go of the button.
- **Pause:** "Pause listening" in the tray icon's menu stops watching your buttons without quitting.
- **Push-to-talk rebindable to any key (with optional modifiers) or mouse button** on every platform: up to 3
  bindings, key/mouse capture UI, optional blocking of the bound key/click, legacy `ptt_button` configs migrate
  automatically. Default binding: `Mouse 4 (Back)`.
- Hardware autodetect: NVIDIA (CUDA), AMD/Intel (DirectML on Windows), Apple Silicon (CoreML) or CPU; GPU backends are
  benchmarked and only preferred when clearly faster. Backend can be overridden in Settings.
- Bring your own AI: **Ollama** (local, built-in model downloader) or **Anthropic, OpenAI, Gemini, Groq, OpenRouter**,
  or any OpenAI-compatible endpoint. API keys are stored in the OS secret store (Windows Credential Manager, macOS
  Keychain, Linux `secret-tool`, with a 0600 file fallback).
- Full computer-control tool set (apps/windows, volume/media, typing/hotkeys/scroll, web, clipboard/files, shell) plus
  six browser tools (snapshot, click, type, navigate, get text, tabs) and plugin tools. Safe / moderate / confirm tiers.
- Bottom-corner overlay HUD with multi-conversation cards (select a card and hold push-to-talk to reply; dismiss with
  the x), tray/menu-bar menu, Settings (General / Skills / Conversations, light/dark/system theme), first-run setup,
  confirm dialogs, auto-update with checksum verification and rollback, autostart, single instance.
- Console CLI (`voicecontroller_cli`) for headless use: `--ask`, `--tool list|<name>`, `--detect`, `--version`,
  `--config-path`.

> **Platform status:** Windows is the mature platform. macOS and Linux **build, pass automated tests and are packaged
> in CI**, but GUI, audio, global input, browser automation and self-update on real macOS/Linux desktops still need
> manual QA (they are `builds-only` in the test matrix). See [docs/QA.md](docs/QA.md),
> [docs/PORTING.md](docs/PORTING.md) and [docs/RELEASE_READINESS.md](docs/RELEASE_READINESS.md).

## Install

### Windows
Download `VoiceController.exe` from the [latest release](../../releases/latest) and run it. No admin rights needed: it
copies itself to `%LOCALAPPDATA%\VoiceController`, creates a Start Menu shortcut, then opens first-run setup.

### macOS (arm64 and x86_64)
1. Download `VoiceController-macos-arm64.zip` (Apple Silicon) or `VoiceController-macos-x86_64.zip` (Intel) — or the
   `.dmg` — from the release.
2. Unzip and move `VoiceController.app` to `/Applications`.
3. If the build is not Developer ID signed and notarized (the current CI builds are ad-hoc signed), right-click the
   app → **Open** once to get past Gatekeeper.
4. It runs as a menu-bar app (`LSUIElement`, no Dock icon).

### Linux (x86_64 and aarch64)
1. Download `VoiceController-linux-x86_64.AppImage` (or `-aarch64`) or the `.tar.gz` from the release.
2. `chmod +x VoiceController-linux-x86_64.AppImage && ./VoiceController-linux-x86_64.AppImage`
3. X11 gives full window/input tool support. Wayland works with the evdev hotkey fallback and helper tools — see
   [Permissions](#permissions) and [Troubleshooting](#troubleshooting).

### First run
On first launch the app downloads the speech runtime pack for your OS/arch and the STT/TTS models (~1 GB, one time,
SHA-256 verified, resumable) into the per-user data directory, showing a setup progress dialog (Retry / Skip GPU
runtime / Quit), then walks through provider setup:

| | Data directory | Logs |
|---|---|---|
| Windows | `%LOCALAPPDATA%\VoiceController` | `<data dir>\logs\voicecontroller.log` |
| macOS | `~/Library/Application Support/VoiceController` | `<data dir>/logs/voicecontroller.log` |
| Linux | `$XDG_DATA_HOME/VoiceController` or `~/.local/share/VoiceController` | `<data dir>/logs/voicecontroller.log` |

On macOS/Linux you can override the data directory with `VC_DATA_DIR=/path`.

## Permissions

**macOS** — grant these in System Settings → Privacy & Security (the app shows a banner in Settings → Controls and
prompts on first use; restart the app after granting Accessibility/Input Monitoring):
* **Microphone** — to record while holding push-to-talk.
* **Accessibility** — for the global push-to-talk tap, typing/hotkey/scroll tools, window tools and browser tools.
* **Input Monitoring** — to observe global key/mouse events for push-to-talk.
* **Automation (Apple Events)** — prompted the first time window/app tools use System Events.

**Linux** — audio uses PipeWire/PulseAudio/ALSA at runtime (no extra packages needed to build). For push-to-talk:
* **X11:** works out of the box (XInput2 + XGrab). `VC_HOTKEY_BACKEND=x11` forces this backend.
* **Wayland:** global hooks do not exist, so the listener reads `/dev/input/event*` (evdev). Either add yourself to the
  `input` group and re-login:
  `sudo usermod -aG input $USER`
  or install the shipped udev rule (preferred):
  ```sh
  sudo cp packaging/linux/99-voicecontroller.rules /etc/udev/rules.d/
  sudo udevadm control --reload-rules && sudo udevadm trigger --subsystem-match=input
  # then log out and back in
  ```
  Key/click suppression is not available on evdev unless you opt in with `VC_EVDEV_SUPPRESS=1` (creates a uinput
  passthrough device).
* **Helper binaries** for Linux tools (windows, apps, typing and scrolling need none): `wpctl` or `pactl` or `amixer`
  (volume), `playerctl` (media), `wl-clipboard`
  (`wl-copy`/`wl-paste`) or `xclip`/`xsel`, `loginctl`/`xdg-screensaver`, `gtk-launch`/`xdg-open`, `tar`. Each tool
  still registers if the helper is missing and returns a message telling you what to install.

## Push-to-talk and rebinding

Hold the bound key/mouse button, speak, release. A short tap (< 200 ms) is replayed as a normal click/key press.

To change the binding: tray menu → **Settings** → **Controls** → **Change**, then press any key (optionally with
modifiers) or mouse button (plain left/right clicks are accepted but warned against; Escape or a 15 s timeout
cancels). You can have up to **3 bindings**; remove with the chip's x; **Reset to default** returns to `Mouse 4 (Back)`.
"Block default action while held" swallows the bound key/button in other apps (warnings are shown for plain typing keys
when this is on). Bindings are saved as `push_to_talk.bindings` in `config.json`; old configs with only
`push_to_talk.button` (`xbutton1` / `xbutton2` / `both`) are migrated on load and the legacy field is still written for
one release.

## Using VoiceController

* Hold push-to-talk, speak, release: the HUD shows Listening → Transcribing → Thinking → Running tool → Done.
* Each command starts its own conversation card; several can run at once. Click a card to select it (accent outline +
  "Selected - hold the record button to reply"), then hold push-to-talk to reply in that conversation. Cards stay until
  dismissed with the **x** or one hour of inactivity. Speech replies are serialised and never play while recording.
* Confirm-tier tools (e.g. shell, lock screen, plugin tools) show an Allow/Deny dialog (Deny default, 30 s timeout
  denies).
* Settings has three pages: **General** (AI provider, model, Test connection, local Ollama models, Controls incl.
  bindings, HUD corner/monitor, speech backend override, updates mode, speak answers, start at login, Privacy),
  **Skills** (built-in and custom skills), **Conversations** (history of commands with tool steps/results, clear
  history). Theme Auto/Light/Dark is in the sidebar and previews live; Cancel reverts.
* Tray/menu-bar menu: status, Settings, Voice feedback, Check for updates, Repair downloads, Open data/logs folder,
  Quit.
* Dev builds (`-DVC_VERSION=0.0.0`): `--say "text"` sends text to the running app (Windows and Unix), `--show-hud` and
  `--show-confirm` demonstrate the HUD/confirm dialog (Unix Qt app).

## Screenshots and screen recording (Windows)

- "Screenshot", "screenshot this window", "snip a region and copy it to the clipboard"
- "Screen record", "record monitor 2 for 30 seconds", "screen record the Chrome window with my mic"
- "Screen record then do open Notepad and type hello" stops by itself when the actions are done
- "Stop recording" (or the Stop button), "open the last recording"

Saved in `Videos\VoiceController` and `Pictures\VoiceController`. Recordings include what the PC plays unless you say
"without sound"; the microphone only when you ask.

## Plugin tools

Add JSON manifests to `<data dir>/tools/` to give the assistant new `command` or `script` tools without recompiling.
See [docs/PLUGIN_TOOLS.md](docs/PLUGIN_TOOLS.md) for the format, safety model and OS notes, and `examples/tools/`.

Existing [MCP](https://modelcontextprotocol.io) servers can be plugged in too, through `mcp.json` in the app data folder:
see [docs/MCP.md](docs/MCP.md).

## Build from source

Windows (Visual Studio 2022+/CMake; use the Visual Studio generator — the msys cmake/Ninja on PATH fails):
```powershell
.\build.ps1          # builds build\Release\VoiceController.exe
.\build\Release\vc_tests.exe
.\build\Release\vc_portable_tests.exe
```

macOS (Homebrew Qt 6) and Linux (Qt 6 base dev packages; see [docs/PORTING.md](docs/PORTING.md) for the apt list):
```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DVC_BUILD_QT=ON        # macOS: add -DCMAKE_PREFIX_PATH="$(brew --prefix qt@6)"
cmake --build build --parallel
ctest --test-dir build --output-on-failure                              # Linux: prefix with xvfb-run -a
```
Packaging: `packaging/macos/make_app.sh` and `packaging/linux/make_appimage.sh` (see [docs/PACKAGING.md](docs/PACKAGING.md)).
The design and history are in [IMPL.MD](IMPL.MD); CMake fragments live in `cmake/modules/*.cmake`.

## Troubleshooting

**Push-to-talk does nothing**
* macOS: check System Settings → Privacy & Security → **Accessibility** and **Input Monitoring** are enabled for
  VoiceController, then restart the app. Settings → Controls shows the exact missing permission.
* Linux Wayland: the HUD/Settings permission banner explains the evdev setup — add your user to the `input` group or
  install `99-voicecontroller.rules` and re-login. Without it `/dev/input/event*` is unreadable. On X11, make sure an X
  session is active (XWayland-only sessions use evdev).
* Windows: make sure the chosen binding is not captured by another app; rebind in Settings → Controls.

**Linux: a tool says a helper is missing** — install the package named in the error (see the helper list above); the
tool remains registered and reports the error to the model. On Wayland, native windows can be listed and focused
through accessibility only (no moving, minimizing or closing), typing and scrolling ask once through the desktop's
Remote Desktop permission, and clicks at screen positions and teach-by-doing are unavailable. The HUD stays on top
only when `LayerShellQt` was present at build time, otherwise the compositor may keep other windows above it.

**Linux: tray icon missing** — GNOME needs an AppIndicator/StatusNotifier extension.

**macOS: "cannot be opened because the developer cannot be verified"** — current CI builds are ad-hoc signed
(not notarized): right-click → Open once, or build/package locally with your Developer ID secrets (see
[docs/PACKAGING.md](docs/PACKAGING.md)).

**No microphone / no audio device** — the app reports the device error on the HUD/log; check the OS input device and
permissions. You can exercise the miniaudio plumbing headlessly with `VC_AUDIO_MANUAL=1 build/vc_unix_tests` (or run
`ctest` normally; the real-device test is skipped unless that env var is set).

**Build fails on Linux/macOS with "Qt 6 not found"** — install Qt 6 dev packages (`qt6-base-dev` on Debian/Ubuntu,
`brew install qt@6` on macOS) and set `-DCMAKE_PREFIX_PATH`, or configure with `-DVC_BUILD_QT=OFF` to skip the app.
CMake downloads the sherpa-onnx C API header during configure (needs network access).

**Linux browser tools report accessibility unavailable** — the Linux build only includes AT-SPI2 support when
GLib/GIO dev packages (`libglib2.0-dev`, `pkg-config`) were installed at build time; rebuild with them present, and
enable browser accessibility (`GNOME_ACCESSIBILITY=1` or Chrome `--force-renderer-accessibility`).

**Where are the logs?** `<data dir>/logs/voicecontroller.log` (see the data directory table above).

## License
TBD (Parakeet is CC BY 4.0, Kokoro is Apache 2.0, miniaudio is MIT/public domain).
