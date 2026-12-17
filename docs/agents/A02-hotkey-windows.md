# A02 - hotkey-windows

**Mission:** replace the Windows-only mouse hook (`src/input/mouse_hook.*`) with a `platform::HotkeyListener` implementation that supports **any key or mouse button**, capture mode and replay.

**Owns:** `src/input/win_hotkey.cpp/.h` (new), `src/input/mouse_hook.*` (delete after migration), the tiny adapter A04 added in `src/input/`, `tests/win/test_win_hotkey.cpp`.
**Do not touch:** Settings UI (A03), `Assistant` internals (A04 owns; you only change which listener `make_hotkey_listener()` returns on Windows - define it in `win_hotkey.cpp`).
**Depends on:** A01 (`Binding`).

## Deliverables
1. `WH_MOUSE_LL` (X1/X2, middle, left/right only in capture mode) **and** `WH_KEYBOARD_LL` hooks on a dedicated message-pump thread; keep the existing robustness: callback does nothing but post/queue, periodic re-install (60 s), injected-input marker (`dwExtraInfo`) so `replay()` does not re-trigger.
2. Matching: a binding fires when its key/button goes down with the required modifiers held; key repeat must not re-fire (send exactly one `down` until `up`); `up` is sent when the main key/button is released even if modifiers were released first. Modifier-only bindings (`key:rightalt`, `key:leftctrl`) work; a modifier-only binding must not break normal Ctrl/Alt shortcuts when `suppress=false`.
3. `suppress=true` swallows both down and up (track pressed state so a swallowed down always swallows its up even if bindings change). Never swallow keys while capture is idle and no binding matches. Never suppress Ctrl+Alt+Del / Win+L (not hookable anyway) or Escape-to-cancel-capture.
4. `capture(cb)`: next key press or mouse button (except plain left/right click) is swallowed and returned as a `Binding` (with the modifiers held at that moment; pressing only a modifier and releasing it yields that modifier as the key); Escape cancels (`invalid` Binding); times out after 15 s with cancel.
5. `replay(binding)`: re-inject a short tap via `SendInput` with the marker (used for the existing "tap < min hold passes the click through" behaviour; for keys replay down+up).
6. Per-monitor/IME/layout safety: use virtual-key codes + scan codes from the hook struct, map to canonical names with a table shared with the Windows `press_hotkey` tool where possible (do not change that tool).
7. Tests: the matching state machine as a pure class (`BindingMatcher`, in `src/platform/binding_matcher.h/.cpp`, portable, also reused by A07/A08) with a table-driven test (repeat, modifier order, suppress bookkeeping); a Windows-only integration test that injects `SendInput` events carrying a test marker is optional and must not fire when a real user is typing.

## Acceptance
* Existing behaviour preserved: default `mouse:x1`, short-tap replay, `--say`/mic flows unchanged.
* New: bind `key:f13`, `key:rightalt`, `key:ctrl+shift+space`, `mouse:middle` and verify with the log (`PTT released after ... ms`).
* `vc_tests` passes; `BindingMatcher` tests also run in `vc_portable_tests`.
