# A09 - qt-shell

**Mission:** the Qt 6 application for macOS and Linux: process entry, tray icon, HUD card stack, confirm dialog, first-run setup progress, theme - implementing `core::Frontend` and driving `core::Assistant`. Visual and behavioural parity with the Windows HUD (`src/ui/overlay.cpp`, `confirm.cpp`, `setup_progress.cpp`, `theme.cpp`).

**Owns:** `src/qt/main_qt.cpp`, `src/qt/qt_frontend.cpp/.h`, `src/qt/hud_overlay.cpp/.h`, `src/qt/tray.cpp/.h`, `src/qt/confirm_dialog.cpp/.h`, `src/qt/setup_dialog.cpp/.h`, `src/qt/theme.cpp/.h`, `cmake/modules/qt.cmake` (defines the `voicecontroller` executable), `tests/unix/test_qt_*.cpp`.
**Do not touch:** `assistant.h`/`frontend.h` (propose changes to the orchestrator), Settings window (A10 - you provide `Frontend::open_settings` calling `qt::SettingsWindow::show(first_run)`; A10 supplies the class, you create a stub with the same header until it lands).
**Depends on:** A04 (header only at first; code against `assistant.h`, use a fake `Assistant` implementation in tests until A04 merges), A05/A06 for real audio/speech.

## Deliverables
1. `qt.cmake`: `find_package(Qt6 COMPONENTS Widgets Network REQUIRED)` (CI installs Qt 6.5+; Linux: `qt6-base-dev`, macOS: Homebrew `qt@6`), `AUTOMOC`, target `voicecontroller` (+ `voicecontroller_offscreen_tests`), links `vc_unix_platform`.
2. **HUD overlay** (`HudOverlay : QWidget`): frameless, translucent, always-on-top (`Qt::WindowStaysOnTopHint | Qt::FramelessWindowHint | Qt::Tool | Qt::WindowDoesNotAcceptFocus`, `WA_ShowWithoutActivating`, `WA_TranslucentBackground`), bottom-right/left of the **primary** screen by default (setting: active window's screen), card stack exactly as the Windows overlay: dot + status + dismiss x top-right, transcript (<= 2 lines), detail (<= 5 lines), selected outline + "Selected - hold the record button to reply", message count, mic meter for the Listening card (poll `Assistant::mic_level()` at 30 Hz), max 6 visible + "N older hidden", pulsing dot, hover states, 1 h idle expiry (call `Assistant::dismiss`), toasts (default 5 s). Click-through for empty space (use per-card input masks via `setMask`/region). macOS: also set `NSWindow` level/`collectionBehavior` (all spaces, full-screen auxiliary) through a tiny `.mm` helper in `src/mac/hud_mac.mm`. Wayland: use `layer-shell-qt` when available, otherwise normal always-on-top with a documented limitation.
3. **Tray:** `QSystemTrayIcon` + menu (status/backend text, Settings, Voice feedback toggle, Check for updates, Repair downloads, Open data/logs folder, Quit) mirroring `App::show_menu`; icon states idle/recording/error (draw the same mic glyph with `QPainter`); macOS menu-bar template image.
4. **Confirm dialog** (`confirm_dialog`): Allow/Deny, Deny default, 30 s timeout; `Frontend::confirm` is called on a worker thread - marshal with `QMetaObject::invokeMethod(..., Qt::BlockingQueuedConnection)`.
5. **First-run setup progress dialog** (parity with `setup_progress.cpp`: progress bar, status text, "Skip GPU runtime", Retry, Quit) driven by `Assistant::start()` progress callbacks (ask the orchestrator for the callback hook if `assistant.h` lacks it).
6. **Theme:** System/Light/Dark palettes identical to `src/ui/theme.cpp` (`Palette`), `QStyleHints::colorScheme()` for System, global stylesheet or custom painting; expose `qt::theme()` for A10.
7. `main_qt.cpp`: `QApplication`, single-instance handshake (A14's API), load `Config`, create `QtFrontend` + `Assistant`, start hotkeys (`Assistant::hotkeys()`), exit codes, `--version`, `--show-hud` demo mode (parity with the Windows dev flag), `--say "text"` (dev builds only).
8. Offscreen tests (`QT_QPA_PLATFORM=offscreen`, runnable in CI): card layout metrics, dismiss/select signals, toast expiry with an injected clock, theme palette values, tray menu actions wired to a fake Assistant.

## Acceptance
* `voicecontroller --version` and the offscreen tests pass in CI on Linux and macOS.
* Manual QA: HUD looks like the Windows one (screenshots in the PR), never steals focus, click-through works, multi-monitor.
