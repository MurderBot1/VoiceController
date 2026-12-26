# QA matrix and manual QA scripts

Status of every feature on every platform, and the manual steps still needed on real hardware.
This file is the single place where "works" is claimed; if a feature is not in this table, it is not verified.

## Status definitions (strict)

| Status | Meaning |
|---|---|
| `verified-by-test` | Covered by an automated headless test that runs in CI (or by `vc_tests`/`vc_portable_tests` on the Windows dev machine for Windows-only code). Headless means no real GUI, audio device, global hook or human interaction; the claim is limited to what the test asserts. |
| `verified-by-human` | A person exercised the feature on that OS on real hardware and it was confirmed. |
| `builds-only` | Compiles (and where noted, runs headless tests or is packaged) in CI, but nobody has run this feature on that OS's real desktop / hardware. A manual QA step is listed below for every `builds-only` cell. |
| `n/a` | Feature does not exist or does not apply on that platform. |

Columns: **Win** = Windows 11 x64 (native Win32 app); **macOS arm64**; **macOS x86_64**; **Linux X11**; **Linux Wayland**.
"Linux X11" and "Linux Wayland" refer to the packaged Qt 6 app / CLI on that session type. `verified-by-test` cells for
Linux/macOS are proven in CI by `.github/workflows/portable.yml` and/or `.github/workflows/unix-app.yml`.

## Matrix

| ID | Feature | Win | macOS arm64 | macOS x86_64 | Linux X11 | Linux Wayland |
|---|---|---|---|---|---|---|
| F1 | Build, install and launch the desktop app (tray/menu-bar, no console window) | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F2 | Packaging artifacts + `--version` smoke in CI (exe; `.zip`/`.dmg` app; `AppImage`/`.tar.gz`) | verified-by-human | verified-by-test | verified-by-test | verified-by-test | verified-by-test |
| F3 | Config schema + legacy `ptt_button` migration (`xbutton1`/`xbutton2`/`both`) | verified-by-test | verified-by-test | verified-by-test | verified-by-test | verified-by-test |
| F4 | Binding parser, canonical names, `describe()`, risky-binding warnings | verified-by-test | verified-by-test | verified-by-test | verified-by-test | verified-by-test |
| F5 | Global push-to-talk listener (any key/mouse binding, capture, suppress, short-tap replay) | builds-only | builds-only | builds-only | builds-only | builds-only |
| F6 | Microphone capture (16 kHz mono, level meter) and TTS playback/stop/interrupt | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F7 | Runtime pack/model selection, installed markers, backend plan (CPU/CUDA/CoreML) | verified-by-test | verified-by-test | verified-by-test | verified-by-test | verified-by-test |
| F8 | First-run provisioning (download ~1 GB pack + models, SHA-256 verify, extract) and setup progress dialog | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F9 | STT (Parakeet) and TTS (Kokoro) inference, incl. GPU backend selection (CUDA/CoreML/DirectML) | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F10 | Multi-conversation Assistant logic (concurrent agents, reply targeting, dismiss cancels + stops TTS, confirm serialisation, history, 1 h expiry) | verified-by-test | verified-by-test | verified-by-test | verified-by-test | verified-by-test |
| F11 | HUD card stack on screen (position, focus-safe, click-through, select/reply, dismiss, toasts, multi-monitor, theme) | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F12 | Tray / menu-bar icon and menu actions | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F13 | Confirm dialog (Allow/Deny, Deny default, 30 s timeout) | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F14 | Settings window (General / Skills / Conversations, live theme preview, Save/Cancel) | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F15 | Push-to-talk rebinding UI (chips, key/mouse capture, warnings, reset, permission banner) | builds-only | builds-only | builds-only | builds-only | builds-only |
| F16 | Built-in tool registration, schemas/tiers parity, argv building and output parsing | verified-by-test | verified-by-test | verified-by-test | verified-by-test | verified-by-test |
| F17 | Built-in tool execution on a real desktop (apps/windows, volume/media, typing/hotkeys/scroll, lock, clipboard/files, shell) | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F18 | Browser tools (6) driven against a real browser | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F19 | Plugin tools + `create_skill`/`create_tool`/`delete_tool` (incl. python script tool, argv safety, timeouts) | verified-by-test | verified-by-test | verified-by-test | verified-by-test | verified-by-test |
| F20 | LLM provider wire formats and agent tool loop (fake provider / scripted CLI E2E) | verified-by-test | verified-by-test | verified-by-test | verified-by-test | verified-by-test |
| F21 | Live provider connection (real API key or local Ollama) and Settings "Test connection" | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F22 | Single instance (second launch brings the running app's Settings to front) | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F23 | Autostart at login and Linux application launcher entry | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F24 | Auto-update asset selection, checksum verify, staged swap and rollback logic | verified-by-test | verified-by-test | verified-by-test | verified-by-test | verified-by-test |
| F25 | Auto-update end-to-end (release N → N+1 on the packaged artifact, relaunch) | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F26 | macOS code signing / notarization / Gatekeeper | n/a | builds-only | builds-only | n/a | n/a |
| F27 | OS permission prompts and guidance (macOS TCC; Linux evdev `input` group / udev rule) | n/a | builds-only | builds-only | builds-only | builds-only |
| F28 | Dev `--say` bridge (dev builds only, `VC_VERSION=0.0.0`) | verified-by-human | builds-only | builds-only | builds-only | builds-only |
| F29 | CLI headless modes (`--version`, `--detect`, `--config-path`, `--tool list` / `--tool <name>`, `--ask`) | verified-by-test | verified-by-test | verified-by-test | verified-by-test | verified-by-test |
| F30 | Wayland layer-shell HUD integration (optional `LayerShellQt`) | n/a | n/a | n/a | n/a | builds-only |

Notes on the table:
* **F1/F2:** macOS and Linux CI builds and packages the app and runs `voicecontroller --version` with
  `QT_QPA_PLATFORM=offscreen`; it never opens a real window or tray icon.
* **F3/F4:** `tests/portable/test_binding.cpp`, `test_binding_matcher.cpp` (all OSes) and
  `tests/test_settings_binding.cpp` (Windows warning lines); Qt capture-chip tests in `vc_qt_settings_tests`.
* **F5:** headless matcher/key-table/capture-session tests run on every OS (`test_binding_matcher.cpp`,
  `tests/test_win_hotkey.cpp`, `test_hotkey_mac.cpp`, `test_hotkey_linux.cpp` incl. an Xvfb XTest test on Linux), but
  no real global hook has been exercised on any desktop since A02/A07/A08 landed.
* **F6:** `test_audio.cpp` verifies miniaudio null-device plumbing (start/stop/level/stop/cancel timing) headless; the
  real device test is `[manual]` (`VC_AUDIO_MANUAL=1`).
* **F7:** `test_provision.cpp` (URLs, markers, CoreML plan); `test_updater_assets.cpp`.
* **F10:** `tests/core/test_assistant.cpp` runs in `vc_unix_tests` on Linux/macOS and in `vc_tests` on Windows.
* **F11/F12/F13/F14:** Qt offscreen tests (`voicecontroller_offscreen_tests`, `vc_qt_settings_tests`) verify card
  layout/selection/dismiss/toast expiry, tray action wiring, confirm-dialog defaults/timeout, setup-dialog
  progress/retry/skip, settings pages, binding chips and theme preview; real window/tray/dialog rendering is builds-only.
* **F16/F17:** `test_tools_unix.cpp` asserts names/schemas/tiers match the Windows tool list and checks argv builders
  and parsers; executing the tools is builds-only.
* **F18:** `test_browser_common.cpp` verifies shared logic (cache/resolve/URL validation/window guard/registration);
  real browsers need manual QA. Note: the AT-SPI2 (GIO) path is compiled in `portable.yml` (installs
  `libglib2.0-dev`); `unix-app.yml` does not install GLib dev packages, so the packaged Linux app builds browser tools
  without AT-SPI2 support unless those packages are present at build time (see gaps).
* **F19/F20/F24:** portable tests run on all three OSes in `portable.yml` and `unix-app.yml`; the fake-provider CLI
  E2E (`tests/unix/e2e_fake_provider.py`) runs on Linux and macOS (arm64) in `portable.yml`.
* **F22:** the POSIX lock-file/notify library is verified by `test_installer_unix.cpp` (incl. two-process test), but
  the Qt app's second-launch → Settings wiring is not.
* **F23:** autostart file contents/paths are verified by `test_installer_unix.cpp`; logging out/in is manual.
* **F25:** asset pick/checksum/staging/rollback logic verified; a real release-to-release update on macOS and the
  AppImage is manual.
* **F28:** `--say` exists only in dev builds (`VC_VERSION=0.0.0`) on Unix, like `--say` on Windows.
* **F29:** Windows CLI registers only `create_skill`, `create_tool`, `delete_tool` (`portable_tools.cpp` is a no-op on
  Windows; the Windows desktop app has its own tool set). Unix CLI registers the portable tool subset, not the full
  Unix tool set (which is linked only into the Qt app). This is a documented difference, not parity.

## Automated tests that run today

| Workflow | Runner(s) | Builds | Tests |
|---|---|---|---|
| `portable.yml` | `ubuntu-latest` x86_64, `macos-latest` arm64, `windows-latest` x86_64 | CLI + all default targets; Linux installs libcurl, X11/Xvfb, GLib dev, pkg-config | Linux: `xvfb-run -a ctest` (portable tests, `vc_unix_tests`, module-local unix targets incl. X11 XTest hotkey test); macOS: `ctest` (same minus X11); Windows: `vc_portable_tests`; CLI smoke `--version/--detect/--config-path/--tool list` on all; fake-provider E2E on Linux + macOS |
| `unix-app.yml` | Linux x86_64 (`ubuntu-22.04`), Linux aarch64 (`ubuntu-22.04-arm`), macOS arm64 (`macos-15`), macOS x86_64 (`macos-15-intel`) | Qt 6 app + CLI + packaging | `ctest` (includes `voicecontroller_offscreen_tests`, `vc_qt_settings_tests`, all unix tests), CLI `--version`, Qt app `--version` offscreen, packaged artifact `--version` smoke |
| `release.yml` | Windows x86_64 + the four unix package entries | Windows app + unix packages | Windows `ctest` (`vc_tests` incl. `tests/core`, `tests/test_win_hotkey`, + `vc_portable_tests`); unix same as `unix-app.yml` |

`vc_unix_tests` (from `cmake/modules/tests_unix.cmake`) compiles `tests/test_main.cpp`, `tests/core/test_assistant.cpp`,
`test_audio.cpp`, `test_browser_common.cpp`, `test_installer_unix.cpp`, `test_provision.cpp`, `test_tools_unix.cpp` and
the OS-specific hotkey test (`test_hotkey_linux.cpp` on Linux, `test_hotkey_mac.cpp` on macOS). Qt tests live in
`voicecontroller_offscreen_tests` / `vc_qt_settings_tests` (only built when Qt 6 is found).

## Coverage gaps (not hidden by the matrix)

1. **No speech self-test in CI.** `voicecontroller_cli` has no `--selftest` / `--provision` on Unix yet, so CI never
   downloads the sherpa-onnx pack/models nor runs real STT/TTS on Linux or macOS (A06's acceptance item). F8/F9 are
   `builds-only` on Unix until that exists and is run.
2. **No real GUI, audio device, global hook, browser, tray or updater run on macOS/Linux** — CI is headless only.
3. **`unix-app.yml` does not install `libglib2.0-dev`** (nor `xvfb-run` wrapper around `ctest`), so the packaged app's
   Linux browser tools are built without AT-SPI2 and `ctest` there skips the X11 integration test. `portable.yml` does
   cover both. Also Qt on Ubuntu 22.04 is 6.2.4 vs Homebrew Qt 6.x on macOS.
4. **`voicecontroller_cli --tool list` is not equal across OSes:** Windows CLI only registers skill tools; Unix CLI
   registers the portable subset, not the full Unix tool set (only the Qt app links `vc_unix_tools`). Full tool parity
   is asserted headlessly by `test_tools_unix.cpp` against the Windows schema list instead.
5. **A03/A02 Windows rebinding** has headless tests and screenshots only if produced by the agent; it is listed
   `builds-only` here until a human verifies it on the dev machine.
6. **macOS signing/notarization** workflows are untested with a real Developer ID certificate.

---

## Manual QA preparation (all platforms)

* Use a throwaway/clean data directory where possible. On macOS/Linux set `VC_DATA_DIR=/tmp/vc-qa` before launching.
  On Windows use a separate Windows user profile or back up `%LOCALAPPDATA%\VoiceController` first.
* Keep `--say` for dev builds only (`-DVC_VERSION=0.0.0`, the local build default).
* Logs: `<data dir>/logs/voicecontroller.log` on all OSes (Windows `%LOCALAPPDATA%\VoiceController\logs\`).
* Record results per row ID (F1...F30) and attach screenshots/log lines to the PR/release notes. If a step fails,
  file the row as failed rather than leaving the table status unchanged.
* Useful headless commands:
  * Linux: `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DVC_BUILD_QT=ON && cmake --build build --parallel && xvfb-run -a ctest --test-dir build --output-on-failure`
  * Linux audio device test: `VC_AUDIO_MANUAL=1 build/vc_unix_tests`
  * macOS: `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DVC_BUILD_QT=ON -DCMAKE_PREFIX_PATH="$(brew --prefix qt@6)" && cmake --build build --parallel && ctest --test-dir build --output-on-failure`
  * fake provider E2E: `python3 tests/unix/e2e_fake_provider.py build/voicecontroller_cli`

---

## Manual QA script — macOS (arm64 and x86_64)

Run on a real Mac for each architecture (Apple Silicon and Intel). Rows marked `builds-only` for macOS are covered here.

**M1 — Install and launch (F1, F27)**
1. Download `VoiceController-macos-<arch>.zip` (or `.dmg`) from the release/workflow artifacts; unzip; move
   `VoiceController.app` to `/Applications`.
2. If unsigned/not ad-hoc only: right-click → Open once. Confirm the app appears in the menu bar with **no Dock icon**
   and no console window.
3. Run `/Applications/VoiceController.app/Contents/MacOS/voicecontroller --version` and confirm the release version.

**M2 — First-run setup and provisioning (F8)**
1. With an empty data dir (`~/Library/Application Support/VoiceController` moved aside), launch the app.
2. Confirm the setup progress dialog appears (progress bar, status text, "Skip GPU runtime", "Quit"), downloads the
   runtime pack and models into the data dir, verifies checksums, and finishes without error.
3. Re-launch: setup is skipped and the tray appears. Check the log for pack/model extraction messages.

**M3 — Permissions (F27)**
1. First microphone capture: macOS shows the Microphone prompt with the `Info.plist` text; deny once and verify the
   error is readable, then allow.
2. Enable Accessibility and Input Monitoring in System Settings → Privacy & Security → VoiceController; verify the
   Settings permission banner disappears / the exact restart message appears when missing.
3. Verify the app does not crash when the hotkey permission is missing; `request_permissions()` opens the correct pane.

**M4 — Push-to-talk and rebinding (F5, F15)**
1. Default binding `mouse:x1`: hold the mouse Back button, speak, release → recording starts/stops once per press.
2. Settings → Controls → Change: bind `key:f13`, then `key:rightalt` (modifier-only), then `key:ctrl+shift+space`,
   then `mouse:middle`. Verify the chips show human-readable names and the warnings for left/right click and plain
   letter keys.
3. Verify "Block default action while held" suppresses the bound key in TextEdit; disable it and verify the key types
   normally. Verify Escape cancels capture and shows the invalid-binding cancel path.
4. Verify short tap (< 200 ms) replays the click/key and does not trigger dictation. Close and reopen Settings: chips
   persist in `config.json` (`push_to_talk.bindings`).
5. Verify a legacy config with only `"button": "xbutton2"` shows a single `Mouse 5 (Forward)` chip.

**M5 — Audio capture and playback (F6)**
1. Hold push-to-talk and watch the HUD level meter respond; release and confirm samples were captured (log line).
2. Enable spoken replies and verify a reply is audible; press push-to-talk during speech and confirm playback stops
   (barge-in) and the next recording starts.

**M6 — STT/TTS inference (F9)**
1. Say a short command; confirm the transcript appears in the HUD and the answer is produced.
2. Settings → backend override: compare Auto vs CPU vs CoreML on Apple Silicon (and CPU-only on Intel); confirm the
   tray tooltip/Settings shows the active backend and that an unavailable backend falls back cleanly.
3. Verify speech in/out works with a selected Kokoro voice and TTS speed change.

**M7 — HUD (F11)**
1. Trigger two commands without dismissing; confirm two cards stack, each selectable by click (accent outline +
   "Selected - hold the record button to reply"), dismissible with the x, and hover/click-through on empty space does
   not steal focus from the active app.
2. Send a toast (e.g. check for updates / error path) and confirm auto-hide. Move the HUD corner in Settings
   (bottom-right/left) and test on a second monitor with "follow active window" monitor mode.
3. Confirm cards expire/dismiss after 1 hour idle and no more than 6 are visible ("N older hidden").

**M8 — Tray menu (F12)**
Open the menu-bar icon and exercise: Settings, Voice feedback toggle, Check for updates, Repair downloads, Open
data/logs folder, Quit. Confirm each opens/acts and the icon changes while recording/error.

**M9 — Confirm dialog (F13)**
Ask for a confirm-tier action (e.g. `run_shell` via plugin tool or `lock_screen`). Confirm the dialog shows Allow/Deny
with Deny focused/default, times out after 30 s (denies), and two concurrent conversations show prompts one at a time.

**M10 — Settings window (F14)**
Check all three pages: General (provider/API key/model, Test connection, Ollama tiers, Controls incl. bindings, HUD
corner/monitor, speech override, updates mode, speak answers, block default action, start at login, Privacy text),
Skills (list, built-in badges, enable toggles, new/edit/delete), Conversations (list with status dots, details, clear
history, live refresh after a command). Switch Auto/Light/Dark live; Cancel reverts a theme preview; Save persists.

**M11 — Built-in tools on the desktop (F17)**
Run representative commands: "Open Calculator" / "open TextEdit", "list windows", "focus window …", "minimize …",
"set volume to 30", "toggle mute", "pause music", "type hello world", "press hotkey …", "scroll down", "lock screen"
(confirm), "what's on my clipboard" / "copy …", "search files …", "open https://example.com". Note any tool that
returns a "install X" error and whether the message is actionable.

**M12 — Browser tools (F18)**
Open `examples/browser_test.html` in a throwaway profile of Safari, Chrome and Firefox. Run `browser_snapshot`,
`browser_click`, `browser_type`, checkbox, `browser_navigate` to `https://example.com`, `browser_get_text`,
`browser_tabs`, a `javascript:` URL (must be rejected), a password field (must refuse), and verify the different-
browser-window guard. Record per browser and per macOS architecture.

**M13 — Live provider and Test connection (F21)**
Configure Ollama (local) and one cloud provider with a real key; use "Test connection", then a voice/`--say` command
to confirm a live answer and tool call. Confirm the key is stored in Keychain/file fallback and not in `config.json`.

**M14 — Single instance (F22)**
With the app running, launch `VoiceController.app` again: no second tray icon appears and the existing window's
Settings opens.

**M15 — Autostart and launcher (F23)**
Toggle "Start at login" in Settings; verify `~/Library/LaunchAgents/com.murderbot1.voicecontroller.plist` is written /
removed; log out and in and confirm the app starts hidden in the menu bar.

**M16 — Auto-update end-to-end (F25)**
Install release N, publish/point at release N+1; Check for updates → download → verify checksum → confirm the bundle is
replaced in place, the app relaunches, `--version` reports N+1, and a simulated failure rolls back to N.

**M17 — Signing / Gatekeeper (F26)**
On a release signed with a Developer ID + notarized: `spctl --assess --type execute -vv /Applications/VoiceController.app`
passes and double-click from Downloads opens without the "unidentified developer" bypass. Without secrets, confirm the
documented right-click → Open workaround works.

**M18 — `--say` bridge (F28)**
Build with `-DVC_VERSION=0.0.0`, launch the app, run `build/voicecontroller --say "hello"` twice and confirm cards are
created in the running app; run it in a release build and confirm the "development builds only" message.

---

## Manual QA script — Linux X11

Run on a real X11 desktop (e.g. Ubuntu 22.04/24.04 on Xorg, GNOME Xorg or KDE X11).

**LX1 — Install and launch (F1, F27, F15 permission banner)**
1. `chmod +x VoiceController-linux-x86_64.AppImage && ./VoiceController-linux-x86_64.AppImage` (also test the `.tar.gz`
   tree). Confirm the tray icon, no terminal required, and `--version` prints the release version.
2. Confirm the app icon appears in the launcher (after the launcher entry step) and the app quits cleanly from the tray.

**LX2 — First-run setup and provisioning (F8)**
Same as M2 with data dir `~/.local/share/VoiceController` (or `VC_DATA_DIR`). Confirm downloads, checksum
verification, tar extraction, setup dialog progress/retry/skip, and that relaunch skips setup.

**LX3 — Hotkey backend / permissions (F27)**
1. On X11, confirm X11 backend is chosen (`VC_HOTKEY_BACKEND=x11` optional) and no `input` group is required.
2. Force evdev (`VC_HOTKEY_BACKEND=evdev`) as a user not in the `input` group: confirm the error names
   `sudo usermod -aG input $USER` and the udev rule. Install `packaging/linux/99-voicecontroller.rules`, reload udev,
   re-login, and confirm evdev works.

**LX4 — Push-to-talk and rebinding (F5, F15)**
Same checks as M4 on X11: default `mouse:x1`, bind `key:f13`, `mouse:x1`, `key:ctrl+shift+space`, modifier-only
`key:rightalt`, warnings, suppression in a text editor, short-tap replay, Escape cancel, persistence, legacy config.

**LX5 — Audio capture and playback (F6)**
Same as M5 with PulseAudio/PipeWire-Pulse; verify level meter, captured samples, spoken reply, barge-in stop.

**LX6 — STT/TTS inference (F9)**
Same as M6: CPU path; if an NVIDIA GPU with CUDA driver is present, test the CUDA backend selection + benchmark and
CPU fallback. Confirm the tray/Settings shows the active backend.

**LX7 — HUD (F11)**
Same as M7 on X11: stack, select/reply, dismiss, click-through/focus-safe, toasts, corner, active-window monitor.

**LX8 — Tray menu (F12)**
Same actions as M8 (note: some desktops need an AppIndicator/StatusNotifier extension for legacy tray icons; record
which desktop was tested).

**LX9 — Confirm dialog (F13)**
Same as M9.

**LX10 — Settings window (F14)**
Same as M10, including helper-binary or backend notes shown.

**LX11 — Built-in tools on the desktop (F17)**
Same as M11. Record which helper packages were installed and what errors appear when missing: `wpctl`/`pactl`/`amixer`, `playerctl`, `xclip`/`xsel`, `loginctl`.

**LX12 — Browser tools (F18)**
Same as M12 with Chrome and Firefox on GNOME X11; enable accessibility if the snapshot is empty
(`GNOME_ACCESSIBILITY=1` / `--force-renderer-accessibility`). Confirm AT-SPI2 support is compiled in (the packaged
AppImage is built without GLib dev in current CI — see gap 3; rebuild locally with `libglib2.0-dev` to test).

**LX13 — Live provider and Test connection (F21)**
Same as M13 (Ollama + one cloud key); verify `secret-tool`/file fallback.

**LX14 — Single instance (F22)**
Launch the AppImage a second time: the first instance's Settings window is shown; no duplicate tray icon.

**LX15 — Autostart and launcher (F23)**
Toggle start at login in Settings; verify `~/.config/autostart/voicecontroller.desktop` and
`~/.local/share/applications/voicecontroller.desktop`; log out/in and confirm it starts.

**LX16 — Auto-update end-to-end (F25)**
With the AppImage and `SHA256SUMS` from release N, update to N+1: download, verify, replace AppImage keeping `.old`,
relaunch, `--version` reports N+1; test a corrupted checksum rejection and rollback.

**LX17 — `--say` bridge (F28)**
Same as M18 (dev build offscreen/desktop).

---

## Manual QA script — Linux Wayland

Run on a real Wayland session (GNOME Wayland and KDE Plasma Wayland). Wayland has known limitations; record which
desktop and compositor version, and note failures that are expected/documented below.

**LW1 — Install and launch (F1)**
Start the AppImage from a Wayland session; confirm tray/menu-bar availability in the shell (AppIndicator extension on
GNOME) and `--version`.

**LW2 — First-run setup and provisioning (F8)**
Same as LX2.

**LW3 — Hotkey backend, evdev permissions and rebinding (F5, F15, F27)**
1. Confirm backend selection picks evdev (not X11) on a Wayland session, with the XWayland caveat.
2. Without the `input` group / udev rule, confirm the exact permission message. Install the udev rule or add the
   group, re-login, verify evdev detects bindings (backend selection log).
3. Bind `key:f13`, `mouse:x1`, `key:ctrl+shift+space` in capture UI; verify capture and recording trigger, and that
   suppression is reported unavailable on evdev unless `VC_EVDEV_SUPPRESS=1` (then test the uinput passthrough).
4. Verify the `--say`/typed-text path works even if hotkeys are blocked by permissions.

**LW4 — Audio capture and playback (F6)**
Same as M5 on PipeWire/Pulse; verify devices open via miniaudio runtime backends.

**LW5 — STT/TTS inference (F9)**
Same as LX6.

**LW6 — HUD (F11, F30)**
Confirm the HUD appears and never steals focus; with `LayerShellQt` available (rebuild with the dev package), confirm
the layer-shell HUD stays above windows and on the right output; without it, record the known always-on-top limitation
on Wayland. Test card stack/select/reply/dismiss/toasts/corner.

**LW7 — Tray menu (F12)**
Same as LX8 under Wayland (GNOME requires the AppIndicator extension).

**LW8 — Confirm dialog (F13)**
Same as M9.

**LW9 — Settings window (F14)**
Same as M10.

**LW10 — Built-in tools on Wayland (F17)**
Expected/documented behavior to verify:
* `list_windows`/`focus_window`/`window_action`: XWayland windows work; native Wayland windows are listed and focused
  through accessibility only, and cannot be moved, minimized or closed.
* `type_text`/`press_hotkey`: go through the RemoteDesktop portal; verify the permission dialog and the refusal message.
* `scroll`: through the RemoteDesktop portal.
* clipboard: `wl-paste`/`wl-copy` (`wl-clipboard`).
* volume: `wpctl` (PipeWire) / `pactl`; media keys via `playerctl`.
* lock: `loginctl lock-session` / `xdg-screensaver`.
Test each and record the result and helper packages installed.

**LW11 — Browser tools on Wayland (F18)**
Same as M12 with Chrome/Firefox on GNOME Wayland: AT-SPI reading/actions work when accessibility is enabled;
coordinate-based click fallback is unavailable on Wayland (verify the error message is clear) and XTest fallbacks do
not apply. Record results per browser.

**LW12 — Live provider and Test connection (F21)**
Same as M13.

**LW13 — Single instance (F22)**
Same as LX14.

**LW14 — Autostart and launcher (F23)**
Same as LX15.

**LW15 — Auto-update end-to-end (F25)**
Same as LX16.

**LW16 — `--say` bridge (F28)**
Same as M18.

---

## Manual QA script — screen capture and reading (macOS, Linux X11, Linux Wayland)

Status: **builds-only** on real desktops. CI runs the MP4/PNG encoders and OCR headlessly, and screenshot + recording on
Xvfb; no capture has been made on a real desktop, and the macOS and Wayland capture paths have never run.

| # | Do | Expect |
|---|---|---|
| SC1 | macOS, first time: "take a screenshot" | Permission message; after enabling Screen Recording and restarting, a PNG in Pictures/VoiceController, without HUD cards. |
| SC2 | "screen record, then open the calculator" | REC indicator with timer, the action runs, the recording stops; the MP4 in Videos (Movies)/VoiceController plays with system sound. |
| SC3 | "screen record with my microphone", then the Stop button | Both system sound and voice, in sync; a card says where the file is. |
| SC4 | "screenshot of a region", drag; repeat and press Esc | Only the region (check on a HiDPI and a second monitor); Esc saves nothing. |
| SC5 | "record the Firefox window" and cover it with another window | Its own content is recorded (X11 needs libXcomposite); closing it ends the recording. |
| SC6 | "screenshot and copy it to the clipboard" | Pasting into an image program gives the picture. |
| SC7 | "open my last recording" | Opens in the default player. |
| SC8 | "what does this window say", then "click on <word>" where clicking is available | Text is right (try a dark theme); coordinates match (macOS: points, also on Retina). |
| SC9 | Wayland: SC1, SC2 and SC8 | The desktop asks what to share; declining gives a clear message; no extra screenshot file is left in Pictures. |
| SC10 | Quit the app while recording | The MP4 is complete and playable. |

## Manual QA script — system tools (macOS and Linux, on real hardware)

None of this can run in CI (it changes the machine). Note the desktop environment and hardware with each result.

- **S1** Timer: "set a timer for one minute": card, chime, spoken; "snooze"; restart the app with one pending.
- **S2** "set volume to 30", "mute", "play/pause" with a music app and with a browser video, "next track".
- **S3** "list audio outputs", switch to a headset and back while music plays. Linux: "turn Spotify down to 20".
- **S4** Brightness get/set on a laptop panel; an external monitor (Linux needs access to /dev/i2c-*, e.g. the `i2c` group).
- **S5** "is Wi-Fi on", Bluetooth off and on, Wi-Fi off and on. macOS: accept the Bluetooth permission prompt.
- **S6** "dark mode on/off/status" (Linux: GNOME, KDE should refuse to switch, Cinnamon).
- **S7** "lock the screen".
- **S8** "sleep"; "shut down", then "cancel the shutdown" within 15 s; then shut down and restart for real with an unsaved document open (it should be able to object).
- **S9** "what is using the most memory/CPU"; end a scratch process of your own.
- **S10** Linux: hibernate on a machine set up for it, otherwise a clear error.

---

## Manual QA script — macOS / Linux app parity (untested on hardware)

**P1 — Keys.** Save an API key in Settings, restart, "Test connection" works with the field empty. A key saved by an
older version is still found; on macOS answer the keychain prompt with "Always Allow". An ad-hoc signed build may ask
again after an update. Linux without a secret service: the key lands in the 0600 file.

**P2 — Active window.** Focus a text editor and ask "what window am I in?" (macOS needs Accessibility for the title; on
Wayland only XWayland windows are seen). Set HUD monitor to "active window" on two monitors, one of them scaled.

**Dictation formatting.** In a plain Markdown editor hold the dictation button for: "toggle bullets", "apples", "pears new
line plums", "toggle bullets thanks", then the same with numbers and boxes. Items get their markers, the text after the
list follows a blank line. "He said open quote hello end quote" gives He said "hello".

**Pause.** Tray menu > Pause listening: the icon turns grey and the push-to-talk button does what it normally does in
other apps. Choose it again to resume; quit while paused and the app starts paused.

**P3 — Dictation.** Dictate "hello new line world" into a chat box: it adds a line and does not send. Switch windows
right after releasing: "Nothing typed".

**P4 — Settings and lifecycle.** Tools page lists tools, deletes a plugin tool, reloads MCP servers. Change the speech
engine and Save: the app restarts (also from the AppImage). Log out during a screen recording: the file plays.

**P5 — Started from Finder / login.** "Run the tests" for a project using a Homebrew tool, and an MCP server started with
`npx`, both work. With Ollama.app installed but not running, "Download" starts it.

---

## Manual QA — desktop control, layouts and teach by doing (macOS / Linux)

Builds in CI; untested on hardware. Use scratch windows only.

* macOS: grant Accessibility, then Input Monitoring (for watching). Linux: AT-SPI enabled; X11 and Wayland sessions.
* `list_windows`, `focus_window`, `window_action` (all five), `close_app`, `open_app` by the name shown in the menu.
* `list_monitors`, `move_window` (each position, two monitors, a panel/dock visible), `save_layout` / `apply_layout`.
* `type_text` with accents and emoji; with a password field focused it must refuse (app and browser).
* `app_snapshot` / `app_click` / `app_type` / `app_get_text` in a text editor and a settings dialog; a Delete button asks first.
* "watch what I do": the indicator never takes focus; the review window shows the steps; a typed password never appears;
  Save, then run the routine. Not available on Wayland.
* Wayland: the first typing request shows the desktop's Remote Desktop permission dialog and asks you to repeat; native
  windows can be listed (through accessibility) but not moved, minimized or closed.

## Manual QA script — Windows (new work since the cross-platform project started)

The Windows app's pre-existing features are `verified-by-human` in the matrix from earlier development (IMPL.MD).
The two rows still `builds-only` on Windows are the new rebinding hook and UI (A02/A03):

**WN1 — Push-to-talk rebinding end-to-end (F5, F15)**
1. Build with `.\build.ps1` and run `build\Release\VoiceController.exe`. Open Settings.
2. Confirm legacy configs with only `push_to_talk.button` (`xbutton1`, `xbutton2`, `both`) show the expected chips;
   confirm the old mouse side-button hold/release and short-tap replay still work after the A02 hook replacement.
3. Bind `key:f13`, then `key:rightalt`, then `key:ctrl+shift+space`, then `mouse:middle` using Change; cancel an active
   capture with Escape; remove a chip; add up to 3 chips; Reset to default returns to `Mouse 4 (Back)`.
4. Verify warnings for plain left/right click, an unmodified letter/digit/space key with "Block default action" on,
   duplicates, and Escape; verify "Block default action while held" suppresses the bound key in another app (e.g.
   Notepad) and that unmodified Ctrl/Alt shortcuts still work when the binding is modifier-only and suppress is off.
5. Trigger voice commands with each binding and confirm log lines `PTT released after ... ms` and correct recording
   start/stop; verify capture UI screenshots in dark and light themes (no layout overflow with 3 chips).
6. Save, restart the app, confirm the bindings persist in `config.json` (`push_to_talk.bindings`) and still fire.

---

## Manual QA — file tools on macOS and Linux (builds and unit tests in CI, untested on hardware)

**FL1 — Trash.** Say "delete <a scratch file> in downloads", approve: it appears in the Trash and can be put back. On macOS,
accept the Documents/Downloads/Desktop folder-access prompt the first time. Try a file on a USB stick: either it goes to
that volume's Trash or it is reported as not deleted.

**FL2 — Open.** "Open downloads" shows the file manager; "open <a PDF>" opens the viewer without asking; a script, a
`.desktop` file or an app asks first and then starts.

**FL3 — Clipboard.** Copy text by voice and paste it into another app; copy in another app and ask what is on the clipboard.
Linux: once under X11, once under Wayland with and without `wl-clipboard` (without it, only XWayland can be reached).

**FL4 — Unzip.** Unzip a downloaded simple `.app.zip` on macOS: the app starts, and Gatekeeper still checks it (quarantine
is kept). Apps with embedded frameworks use symbolic links, which `unzip_file` leaves out (as on Windows) and reports:
those do not run. Unzip an AES-password zip on both systems.

**FL5 — First-run setup.** With an empty data folder, the speech runtime and models download and unpack, and speech works
(the runtime libraries are reached through symbolic links).

