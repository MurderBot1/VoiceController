# A07 - hotkey-macos

**Mission:** `platform::HotkeyListener` for macOS using a **CGEventTap**.

**Owns:** `src/mac/hotkey_mac.mm`, `src/mac/permissions_mac.mm/.h`, `cmake/modules/hotkey_mac.cmake`, `tests/unix/test_hotkey_mac.cpp`.
**Do not touch:** `hotkey.h`; use the shared `BindingMatcher` from A02 (`src/platform/binding_matcher.h`; until A02 lands, write against the interface in A02's README and keep a local copy behind the same name that A02's version replaces).
**Depends on:** A01.

## Deliverables
1. Event tap (`kCGSessionEventTap`, `kCGHeadInsertEventTap`, `kCGEventTapOptionDefault` when any binding has `suppress=true`, else listen-only) on a dedicated thread with its own `CFRunLoop`; masks: key down/up, flags changed (modifier keys), other mouse down/up (X1/X2/middle), left/right mouse only during capture. Re-enable the tap on `kCGEventTapDisabledByTimeout/UserInput` (the macOS equivalent of Windows hook removal).
2. Key mapping `CGKeyCode` <-> canonical key name (ANSI + ISO layouts; function keys f1-f20; keypad; modifiers from `kCGEventFlagsChanged` with left/right distinction via `NX_DEVICELCTLKEYMASK`-style bits). Mouse buttons: `kCGMouseEventButtonNumber` 2=middle, 3=x1(back), 4=x2(forward).
3. Permissions (`permissions_mac`): `AXIsProcessTrusted()` (Accessibility) and `CGPreflightListenEventAccess()`/`CGRequestListenEventAccess()` (Input Monitoring); `permission_problem()` returns exact instructions ("System Settings > Privacy & Security > Accessibility: enable VoiceController, then restart") when missing; expose `request_permissions()` that opens the right Settings pane via `x-apple.systempreferences:` URLs. The tap must not crash when permission is missing; `start()` returns false + message.
4. `capture`, `replay` (post synthetic events tagged with a marker in `kCGEventSourceUserData`), `set_bindings`, same semantics as `hotkey.h` / A02's matcher (no repeat re-fire; modifier-only bindings; suppress bookkeeping).
5. Tests (headless, CI macos-latest): key-code table round trips (every canonical name maps both ways), matcher integration with synthetic event structs (no real tap), permission-message formatting. The real tap is manual QA.

## Manual QA (human, real Mac)
Grant Accessibility + Input Monitoring; bind `key:f13`, `key:rightalt` (Option), `mouse:x1`; verify push-to-talk fires once per press, suppression works in TextEdit, capture UI returns the right names, tap survives sleep/wake.
