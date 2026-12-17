# A10 - qt-settings

**Mission:** the Settings window for the Qt app with full parity to the Windows window (`src/ui/settings.cpp`): sidebar with **Settings / Skills / Conversations**, light/dark/system theme switch, and the new **push-to-talk rebinding** control.

**Owns:** `src/qt/settings_window.cpp/.h`, `src/qt/pages/*` (general, skills, conversations), `src/qt/binding_capture.cpp/.h` (the "press a key or mouse button" widget), `cmake/modules/qt_settings.cmake`, `tests/unix/test_qt_settings.cpp`.
**Do not touch:** HUD/tray/main (A09). Use A09's `qt::theme()` and `QtFrontend`; until A09 merges, develop against a minimal stub with the same header names.
**Depends on:** A09 skeleton, A01 (`Binding`), A04 (`Assistant::hotkeys()`).

## Deliverables (match the Windows behaviour 1:1; read `settings.cpp`, `IMPL.MD` UI sections)
1. **General page:** AI backend card (provider dropdown with the 7 providers, server URL, API key stored via the OS secret store (`app/secrets`), model field + model menu from *Test connection*, Test connection button/status), Local models card (Ollama tiers with hardware-fit badges, Download/Use/Cancel with progress, Ollama install/start via `agent/providers/model_manager`), Controls card (**Push-to-talk binding(s)**, HUD position, HUD monitor, speech engine override incl. CoreML on macOS, updates mode, speak answers, block default action, start at login), Privacy card. Save/Cancel semantics as Windows (theme preview reverts on Cancel).
2. **Push-to-talk binding control (`BindingCapture`):** shows the current bindings as chips (`Binding::describe()`), "Change" -> capture mode via `Assistant::hotkeys().capture(...)` showing "Press the key or mouse button... (Esc to cancel)", up to 3 bindings, remove button per chip, "Reset to default" (`mouse:x1`), warning text for risky choices (plain left/right click, a letter key without modifier since it will block typing when suppress is on), and the OS permission banner from `HotkeyListener::permission_problem()` with a button that calls A07's `request_permissions()` on macOS. Persist to `Config::ptt_bindings`, apply through `Assistant::apply_config()`.
3. **Skills page:** list with enable toggles and Built-in badge, name/description/instructions editors, New/Save/Delete, built-ins read-only (`agent/skills`).
4. **Conversations page:** history list (newest first, status dot, time, step count) + details (transcript, tool steps with results, answer/error, provider/model, duration), Clear history, live refresh when `Assistant` reports a finished command (signal from `QtFrontend`).
5. Theme switch (System/Light/Dark) applies live and persists.
6. Offscreen tests: page switching, binding chip add/remove/reset using a fake listener, config round trip incl. migration from `ptt_button`, skills CRUD against a temp `skills.json`, conversations rendering from a temp `conversations.json`.

## Acceptance
* Offscreen tests pass in CI (Linux + macOS). Screenshots of all three pages in light and dark (grab with `QWidget::grab()` in an offscreen test and attach to the PR).
* Manual QA: rebinding end-to-end with A07/A08 on real hardware.
