# Release readiness report (A15, after A01–A14 merge)

**Bottom line:** the Windows release path (single exe, tests, auto-update) is healthy and unchanged. macOS and Linux
**build, pass headless tests and produce packaged artifacts in CI**, but **no GUI, audio, global input, browser tool or
updater swap has been run on real macOS/Linux hardware**. Ship the Unix artifacts as a **beta / "needs manual QA"**
only, or hold the "feature parity" claim until the manual QA checklist below is executed. Details per feature:
[`docs/QA.md`](QA.md); platform status and gaps: [`docs/PORTING.md`](PORTING.md).

## Verified by automated tests (CI)

* Shared core on all OSes: `vc_portable_tests` (LLM wire formats, agent tool loop, skills, history, plugins/create-tool,
  process runner, config + legacy `ptt_button` migration, binding parser/matcher, updater asset selection, core
  assistant logic with a fake frontend/provider: concurrent conversations, reply targeting, dismiss, TTS-stop,
  confirm serialisation, 1 h expiry).
* Unix-only headless tests (`vc_unix_tests` + module targets): miniaudio null-device audio plumbing, provision URL/marker
  logic + CoreML backend plan, tools registration/schema parity + argv/parsers, browser shared logic, macOS key table/
  permission messages, Linux key map/evdev/backend selection + Xvfb XTest hotkey integration, autostart file contents,
  staged swap/rollback, single-instance lock across two processes.
* Qt offscreen tests on Linux x86_64/aarch64 + macOS arm64/x86_64: HUD card layout/select/dismiss/toast expiry, tray
  action wiring, confirm/setup dialog behaviour, settings pages/skills/conversations, binding chips/capture, theme.
* Packaging: macOS `.app` → `.zip`/`.dmg`; Linux `AppImage` + `.tar.gz`; all smoke-tested with `--version` offscreen;
  `SHA256SUMS` attached to releases.
* CLI: smoke tests on all 3 OSes; new scripted fake-provider E2E (`tests/unix/e2e_fake_provider.py`) on Linux and macOS.

## What needs human testing on real hardware (all `builds-only` in QA.md)

macOS arm64 + x86_64: app launch/tray (M1), first-run download/setup (M2), TCC prompts (M3), global CGEventTap
push-to-talk + rebind capture (M4), mic/playback (M5), real STT/TTS/CPU vs CoreML (M6), HUD focus/click-through (M7),
tray menu (M8), confirm dialog (M9), Settings pages (M10), all built-in tools (M11), browser tools against
Safari/Chrome/Firefox (M12), live provider (M13), single instance (M14), autostart (M15), N→N+1 update (M16),
signing/notarization/Gatekeeper (M17), `--say` (M18).

Linux X11: same list as LX1–LX17 (X11 hotkey backend, tools via X11/AT-SPI and wpctl/playerctl/xclip, browser AT-SPI).

Linux Wayland: LW1–LW16, plus known limitations to confirm/communicate: evdev permission (input group/udev rule),
key suppression unavailable unless `VC_EVDEV_SUPPRESS=1`, native windows cannot be moved,
minimized or closed, typing asks through the Remote Desktop portal, no teach-by-doing, HUD always-on-top limited unless `LayerShellQt` was present at build time.

Windows: new A02/A03 rebinding hook + Settings capture UI (WN1) — headless tests pass, real end-to-end check pending.

## Known gaps / risks

1. **No CLI speech self-test in CI.** `voicecontroller_cli` lacks `--selftest`/`--provision` on Unix, so no CI job
   downloads packs/models or asserts a real transcript. Unix STT/TTS (F8/F9) is builds-only.
2. **`unix-app.yml`** does not install `libglib2.0-dev` (packaged Linux app builds browser tools without AT-SPI2) and
   does not wrap `ctest` in `xvfb-run` (X11 integration test skips there; `portable.yml` covers both). Ubuntu 22.04 Qt is
   6.2.4 vs Homebrew Qt 6.x on macOS. Add `libglib2.0-dev` and `xvfb-run -a` for parity if approved by the orchestrator.
3. **Tool list parity:** `voicecontroller_cli --tool list` differs from Windows (Windows CLI registers skill tools only;
   Unix CLI registers the portable subset, not the full Unix set linked only into the Qt app). Full names/schemas/tiers
   are covered by `test_tools_unix.cpp`, not by the CLI.
4. **Signing/notarization** is wired behind optional secrets and has never run with a real Developer ID certificate;
   artifacts are ad-hoc signed and Gatekeeper will warn.
5. **Intel macOS runner** (`macos-15-intel`) is GitHub's last Intel image (supported ~until Aug 2027).
6. **CI status could not be checked from this worktree** (no authenticated `gh`); the last known main commits include
   Unix/Qt compile fixes. Re-run `portable.yml` + `unix-app.yml` on the merged branch before tagging a release.
7. `--say` is dev-build only on Unix (same as Windows); the Unix HUD has no Windows-style `--show-settings` flag.

## Recommendation

* Windows: release as before (after `vc_tests` + `vc_portable_tests` pass on the merge commit and WN1 is done).
* macOS/Linux: publish the artifacts as a clearly labelled beta and complete the manual QA scripts in `docs/QA.md`;
  only then upgrade `builds-only` cells to `verified-by-human` and claim parity.
