# Agent task index

Read `docs/XPLAT_ARCHITECTURE.md` first. Each agent has one README in this folder. An agent works **only inside the files it owns**;
anything else is requested from the orchestrator.

| ID | Agent | Wave | Depends on |
|---|---|---|---|
| A01 | binding-spec: `Binding` implementation, config migration | 1 | contracts |
| A04 | core-refactor: extract `core::Assistant`, Windows app adopts it | 1 | contracts |
| A05 | audio-unix: Recorder/Player with miniaudio | 1 | - |
| A06 | speech-unix: sherpa-onnx packs, loader, provisioning, GPU detect | 1 | - |
| A11 | tools-unix: system/input/window/lock tools for macOS+Linux | 1 | - |
| A13 | packaging-ci: macOS app/dmg, Linux AppImage, release workflow | 1 | - |
| A14 | updater-unix: updater assets, self-replace, autostart, single instance | 1 | - |
| A02 | hotkey-windows: new hook implementation + capture/replay | 2 | A01 |
| A07 | hotkey-macos: CGEventTap | 2 | A01 |
| A08 | hotkey-linux: X11 + evdev | 2 | A01 |
| A09 | qt-shell: Qt app, tray, HUD cards, confirm, setup progress, theme | 2 | A04 (header only to start) |
| A10 | qt-settings: Settings window (General/Skills/Conversations) + binding capture | 2 | A09 skeleton, A01 |
| A12 | browser-unix: browser tools via macOS AX / Linux AT-SPI | 2 | A11 conventions |
| A03 | rebind-ui-windows: Settings UI for rebinding on Windows | 3 | A01, A02 |
| A15 | qa-docs: test matrix, manual QA, docs, integration verification | 3 | all |

Wave 1 agents start immediately (they only need the contracts). Wave 2 starts as soon as A01 is merged (small, fast). Wave 3 last.

## Rules for every agent
1. Work in your own git worktree/branch named `agent/<ID>-<name>`. **Never push to `main`.** You may push your branch to `origin` as `agent/<ID>-<name>` to trigger CI.
2. Own only the files listed in your README. If you need a change elsewhere, write it in your final report ("Requests for the orchestrator").
3. Keep the **Windows build green**: `powershell -NoProfile -File build.ps1` then `build\Release\vc_tests.exe` and `build\Release\vc_portable_tests.exe` must pass (Visual Studio generator; the msys cmake on PATH fails with Ninja).
4. macOS/Linux code is verified by CI (`.github/workflows/portable.yml`): push your branch and watch `gh run list --branch <branch>`. Fix until green. State clearly what is only "compiles in CI".
5. Code style: C++20, no exceptions across module boundaries, UTF-8 `std::string` at interfaces, narrow `"..."` path literals, `#ifdef _WIN32` only inside files that are meant to be portable.
6. Tests: every logic unit gets a headless test (`tests/portable/` or `tests/unix/`). No tests that touch the user's real apps, clipboard, tools folder or config: use temp dirs and the existing `set_*_for_tests` hooks.
7. Commit in small logical commits, message ends with `Co-Authored-By: <your agent name>`. One feature = one commit series; the orchestrator pushes to `main` after each merged feature.
8. Final report (<= 40 lines): branch, files changed, tests run + results, CI run URLs, what is verified vs untested, requests for the orchestrator, manual QA steps.
9. Do not run downloaded third-party executables except your own build outputs. Never kill processes you did not start.
