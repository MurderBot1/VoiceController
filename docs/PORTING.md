# Platform status (macOS and Linux)

Status: **all planned pieces are implemented and build in CI, but macOS and Linux desktop behaviour is not yet
verified on real hardware.** Treat the Unix builds as beta: CI proves compile + headless logic tests + packaging
smoke tests only. Per-feature status is tracked in [`docs/QA.md`](QA.md); the one-page summary is
[`docs/RELEASE_READINESS.md`](RELEASE_READINESS.md).

## What exists now

| Area | Windows | macOS / Linux |
|---|---|---|
| Desktop app | native Win32/Direct2D | **Qt 6 Widgets** (`voicecontroller` target): HUD card stack, tray, confirm dialog, setup progress dialog, Settings (General/Skills/Conversations + rebinding) |
| Shared assistant logic | `core::Assistant` + Win32 front end | same `core::Assistant` + `QtFrontend` |
| Push-to-talk | low-level mouse+keyboard hooks (`src/input/win_hotkey.*`) | macOS CGEventTap (`src/mac/hotkey_mac.mm`); Linux X11 XInput2/XGrab + evdev fallback (`src/linux/hotkey_*.cpp`) |
| Rebinding | `Binding` config + Settings chips/capture | same `Binding` contract and config migration; Qt binding capture UI |
| Audio | WASAPI/waveOut | miniaudio vendored single header, dlopen'd PulseAudio/ALSA/JACK on Linux, CoreAudio frameworks on macOS |
| Speech | sherpa-onnx DLL packs (delay-loaded) | sherpa-onnx v2.0.4 packs downloaded and `dlopen`'d at runtime (`src/posix/speech_engine_unix.cpp`, `provision_unix.cpp`, `gpu_detect_unix.cpp`); CPU on both, CUDA on Linux NVIDIA, CoreML on Apple Silicon |
| Built-in tools | full set in `src/tools/*.cpp` | full set via `src/tools/builtin_unix.cpp` (`src/posix/tools_unix_common.cpp`, `src/mac/tools_mac.mm`, `src/linux/tools_linux.cpp`), names/schemas/tiers matching Windows |
| Browser tools | UI Automation | macOS Accessibility (`src/mac/browser_mac.mm`); Linux AT-SPI2 via GDBus/GIO + XTest fallbacks (`src/linux/browser_linux.cpp`) |
| Plugin tools / skills / history | yes | same portable code |
| Install / autostart / single instance | Start Menu, HKCU Run, mutex | Linux `.desktop` entries + XDG autostart; macOS LaunchAgent; `flock` + Unix-socket single instance (`src/posix/`) |
| Auto-update | single-exe swap | asset selection for all OS/arch (`src/platform/update_assets.cpp`); self-update replaces Linux AppImage / macOS `.app` bundle with rollback (`src/posix/self_update_unix.cpp`) |
| Packaging | `VoiceController.exe` + `.sha256` | macOS `.app` → `VoiceController-macos-<arch>.zip`/`.dmg`; Linux `VoiceController-linux-<arch>.AppImage` + `.tar.gz`; `SHA256SUMS` |
| Console CLI | `voicecontroller_cli` (portable targets, Windows CLI registers skill tools only) | `voicecontroller_cli`: `--ask`, `--tool list\|<name>`, `--detect`, `--version`, `--config-path`; registers the *portable* tool subset |

## How to build and test locally

Linux (Ubuntu 22.04+ or similar):

```sh
sudo apt-get install -y build-essential cmake pkg-config libcurl4-openssl-dev \
  qt6-base-dev qt6-base-dev-tools qt6-qpa-plugins libgl1-mesa-dev libegl1-mesa-dev \
  libxkbcommon-dev libxkbcommon-x11-0 libdbus-1-dev libxtst-dev libx11-dev libxi-dev \
  xvfb xauth patchelf desktop-file-utils file libglib2.0-dev libpulse-dev libssl-dev zlib1g-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DVC_VERSION=0.0.0 -DVC_BUILD_QT=ON
cmake --build build --parallel
xvfb-run -a ctest --test-dir build --output-on-failure
```

macOS (with Homebrew Qt 6):

```sh
brew install qt@6
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DVC_VERSION=0.0.0 -DVC_BUILD_QT=ON \
      -DCMAKE_PREFIX_PATH="$(brew --prefix qt@6)"
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

* `cmake/modules/*.cmake` are auto-included on non-Windows (see `docs/XPLAT_ARCHITECTURE.md`); `VC_BUILD_QT=OFF` builds
  without the Qt app. Without Qt the app target is skipped with a warning and the portable/unix tests still build.
  `cmake/modules/tests_unix.cmake` builds the shared `vc_unix_tests`; Qt tests are `voicecontroller_offscreen_tests`
  and `vc_qt_settings_tests` (`QT_QPA_PLATFORM=offscreen`).
* Packaging: `packaging/linux/make_appimage.sh`, `packaging/macos/make_app.sh` (see [`docs/PACKAGING.md`](PACKAGING.md)).
* Manual audio device test: `VC_AUDIO_MANUAL=1 build/vc_unix_tests`.
* E2E CLI check with a fake provider: `python3 tests/unix/e2e_fake_provider.py build/voicecontroller_cli`.
* CI: `.github/workflows/portable.yml` (CLI/portable/unix tests on Linux+macOS+Windows, Xvfb on Linux, fake-provider
  E2E on Linux/macOS), `.github/workflows/unix-app.yml` (Qt app + packaging on Linux x86_64/aarch64 and macOS
  arm64/x86_64), `.github/workflows/release.yml` (Windows release + unix assets).

## Per-OS data, logs and secrets

| Item | macOS | Linux |
|---|---|---|
| Data dir | `~/Library/Application Support/VoiceController` | `$XDG_DATA_HOME/VoiceController` or `~/.local/share/VoiceController` |
| Override | `VC_DATA_DIR` (macOS/Linux only) | `VC_DATA_DIR` |
| Config (`config.json`) | in data dir | in data dir |
| Logs | `<data dir>/logs/voicecontroller.log` (rotated `.1`) | same |
| Tools (`tools/*.json`) | `<data dir>/tools` | `<data dir>/tools` |
| API keys | macOS Keychain via `security`; falls back to 0600 file in data dir | `secret-tool` (libsecret); falls back to 0600 file in data dir |
| Autostart | `~/Library/LaunchAgents/com.murderbot1.voicecontroller.plist` | `~/.config/autostart/voicecontroller.desktop` + `~/.local/share/applications/voicecontroller.desktop` |
| Runtime lock/socket | `$VC_RUNTIME_DIR`/`$XDG_RUNTIME_DIR`/`$TMPDIR` | same |

## macOS permission notes

* **Microphone:** first capture triggers the TCC prompt; `Info.plist` carries `NSMicrophoneUsageDescription`. When
  `MACOS_SIGNING_IDENTITY` is set (Developer ID, hardened runtime), the build signs with the
  `com.apple.security.device.audio-input` and `disable-library-validation` entitlements; ad-hoc builds are signed
  without entitlements.
* **Accessibility** (`AXIsProcessTrusted`): required for CGEventTap push-to-talk, `type_text`/`press_hotkey`/`scroll`,
  window control tools and browser tools. Enable in System Settings → Privacy & Security → Accessibility.
* **Input Monitoring** (`CGPreflightListenEventAccess`/`CGRequestListenEventAccess`): required to observe global
  key/mouse events. Enable in Privacy & Security → Input Monitoring.
* **Apple Events / Automation:** window list/focus and quit-app scripts use System Events; `NSAppleEventsUsageDescription`
  covers the prompt. First use of `osascript` against System Events also triggers an Automation prompt.
* After granting Accessibility/Input Monitoring the app may need a restart (the Settings banner reports the exact
  instruction; `request_permissions()` opens the right pane).
* The app is ad-hoc signed unless the `MACOS_*` secrets in `docs/PACKAGING.md` are configured; without notarization
  Gatekeeper will warn on downloaded copies (right-click → Open once).

## Linux notes (X11 and Wayland)

* **X11:** the hotkey listener uses XInput2 raw events for detection and `XGrabKey`/`XGrabButton` for suppression;
  `VC_HOTKEY_BACKEND=x11` forces it. Input tools use XTest when available, otherwise `xdotool`.
* **Wayland:** global hooks do not exist by design; the listener falls back to reading `/dev/input/event*` via evdev
  (`VC_HOTKEY_BACKEND=evdev`). This needs either the `input` group (`sudo usermod -aG input $USER`, then re-login) or the
  shipped udev rule `packaging/linux/99-voicecontroller.rules` (`TAG+="uaccess"` on `/dev/input/event*`). Key
  suppression is unavailable on evdev unless `VC_EVDEV_SUPPRESS=1` (creates a uinput passthrough device; opt-in).
  Capture/replay of synthetic keys on Wayland needs `wtype`/`ydotool` (and `ydotoold`).
* **HUD:** `LayerShellQt` is used when found at configure time (`VC_HAVE_LAYER_SHELL`); otherwise the HUD is a normal Qt
  always-on-top tool window, which some compositors restrict on Wayland.
* **Tool helper binaries** (the tool always registers; missing helpers produce an actionable error):
  `xdotool`, `wmctrl`, `xprop` (X11 windows/input/scroll), `kdotool` (KDE Wayland window actions), `wtype`/`ydotool`
  (Wayland typing/hotkeys/scroll), `wpctl` or `pactl` or `amixer` (volume), `playerctl` (media), `wl-paste`/`wl-copy`
  or `xclip`/`xsel` (clipboard), `loginctl`/`xdg-screensaver` (lock), `gtk-launch`/`xdg-open` (apps), `tar` (pack
  extraction; bz2 for Linux packs).
* **Wayland limitations:** `list_windows`/`focus_window`/`window_action` need XWayland or `kdotool`; maximize and
  snap-window are not supported on Wayland; coordinate-based browser clicks are unavailable (AT-SPI read/actions still
  work when accessibility is enabled); scrolling needs `ydotool` or xdotool under XWayland.
* **Browser tools:** the Linux implementation compiles the AT-SPI2 path only when GLib/GIO dev packages
  (`libglib2.0-dev`, `pkg-config`) are present at configure time; otherwise it builds stubs that report accessibility
  unavailable (X11 input fallbacks still compile). `portable.yml` installs GLib dev; `unix-app.yml` and the packaged
  AppImage currently do **not** — see gaps below.
* **Tray icon:** uses `QSystemTrayIcon`; on GNOME it needs an AppIndicator/StatusNotifier extension.

## Known gaps and unverified areas

1. **No real-hardware verification** of macOS/Linux GUI, audio devices, global hooks, tray, browser automation,
   autostart login behaviour or self-update; run the manual QA scripts in `docs/QA.md`.
2. **No Unix speech self-test in CI:** `voicecontroller_cli` lacks `--selftest`/`--provision`; packs/models are never
   downloaded in CI, so STT/TTS and pack extraction are unverified on Unix at runtime.
3. **CI packaging differences:** `unix-app.yml` does not install `libglib2.0-dev` or use `xvfb-run`; Ubuntu 22.04 ships
   Qt 6.2.4 (Homebrew Qt 6.x on macOS); `macos-15-intel` is a temporary Intel runner.
4. **CLI tool-list parity:** Unix CLI registers only the portable subset; Windows CLI only skill tools; full Unix tool
   parity lives in the Qt app and is asserted by `test_tools_unix.cpp` against the Windows schemas, not by the CLI.
5. **macOS signing/notarization** is untested with a real Developer ID certificate; artifacts are ad-hoc signed.
6. **`--say`** exists only in dev builds (`VC_VERSION=0.0.0`) on Unix; there is no `--show-settings` dev mode on Unix
   (HUD/confirm demo flags `--show-hud`, `--show-confirm` exist).
7. Secret fallback file is plaintext protected only by file mode; on macOS `security add-generic-password -w <key>`
   briefly exposes the key in the process list.
8. On Windows, `voicecontroller_cli --ask` receives arguments in the ANSI code page; non-ASCII `--ask` text is
   reliable on macOS/Linux only.
