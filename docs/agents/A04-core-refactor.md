# A04 - core-refactor

**Mission:** extract all behaviour out of the Win32 `App` class (`src/app/app.cpp/.h`) into the portable `core::Assistant` (`src/core/assistant.h`), so the Windows app and the Qt app share it. **Windows behaviour must not change.**

**Owns:** `src/core/assistant.cpp` (+ helper files in `src/core/`), `src/app/app.h/.cpp`, `tests/core/` (tests built into `vc_tests` via the existing glob, or `tests/portable/` when they need no Windows headers), `cmake/modules/core.cmake` for the non-Windows source list.
**Do not touch:** `src/ui/*` look and feel, `hotkey.h`/`frontend.h`/`assistant.h` public signatures (propose changes to the orchestrator first).

## What moves into `Assistant` (read `app.cpp` and `IMPL.MD` "Multi-conversation HUD")
Sessions (one `agent::Agent` each), `begin_session`, `process_clip`, `handle_text`, `submit_text`, reply targeting via `Frontend::selected_card`, per-session cancel, dismiss/expiry handling, TTS queue (`speak`, one at a time, not while recording, stops on dismiss via `Player::play(..., cancel)`), confirm serialisation, history recording, rate-limit fallback, hardware detect + provisioning + speech init + backend benchmark/failed-backend/crash-marker logic (`init_speech_async`), recorder/player ownership, mic level, `idle()`, skills prompt injection, plugin loading, hotkey listener ownership (`make_hotkey_listener()`; on Windows keep using the existing `mouse_hook` until A02 lands - hide it behind a small adapter implementing `HotkeyListener` in `src/input/` that A02 will replace).
Things that stay in the Windows `App`: Win32 window/tray/menu, overlay + settings + confirm + setup windows (these become the Windows `Frontend`), self-update scheduling UI, relaunch.

## Deliverables
1. `src/core/assistant.cpp` implementing `assistant.h` (Impl idiom). Pure C++ + existing portable modules; compile it into `vc_core` on Windows (already globbed) and into the non-Windows build through `cmake/modules/core.cmake` **once** `SpeechEngine`/audio exist for that OS (A05/A06) - until then guard with `if(TARGET ...)`/`if(EXISTS ...)` so Linux/macOS CI stays green.
2. Windows `App` implements `core::Frontend` (map `CardKind` <-> `HudKind`, UTF-8 <-> UTF-16) and owns an `Assistant`; all old code paths removed from `app.cpp`.
3. Tests with a **fake `Frontend`** and a fake provider: new conversation -> card sequence (Transcribing/Thinking/Running/Done), reply into selected card keeps agent memory, dismiss cancels and removes, dismiss stops TTS (use a fake player seam: add `core::AudioSink` interface if needed), two concurrent conversations, confirm serialisation, 1 h idle expiry (inject a clock), history entry per exchange. Inject speech via a `core::SpeechBackend` interface so tests do not need models (keep `SpeechEngine` the default implementation).
4. `docs/XPLAT_ARCHITECTURE.md` stays accurate: list any interface additions in your report.

## Acceptance
* Windows app behaves exactly as before: run the manual checks in `IMPL.MD` and the dev flows `--say` (three concurrent conversations, a reply, dismiss) - capture log lines as evidence.
* `vc_tests` passes, new core tests included. `app.cpp` is < 40% of its current size.
