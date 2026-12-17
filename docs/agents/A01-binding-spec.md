# A01 - binding-spec

**Mission:** implement the portable `Binding` type (`src/platform/hotkey.h`) and migrate config to `ptt_bindings`. Everyone else depends on this, so it must be small, correct and merged first.

**Owns:** `src/platform/binding.cpp` (new), `src/app/config.h/.cpp` (only the new fields/migration), `tests/portable/test_binding.cpp`.
**Do not touch:** `hotkey.h` signatures (ask the orchestrator), UI code, hook code.

## Deliverables
1. `Binding::to_string/parse/parse_list/list_to_string/describe/operator==` per the contract and the canonical key-name table in `docs/XPLAT_ARCHITECTURE.md`.
   * Parsing is case-insensitive, trims spaces, accepts aliases (`ctrl`/`control`, `cmd`/`win`/`super`/`meta`, `esc`, `return`, `del`, `back`->`x1`, `forward`->`x2`) and canonicalises output.
   * Modifier keys as the *key* (e.g. `key:rightalt`, `key:leftctrl`) must work with `modifiers == 0`. Reject: empty, unknown key names, `mouse:` buttons other than left/right/middle/x1/x2, duplicate modifiers.
   * `mouse:left` and `mouse:right` parse but `describe()` warns in a `warning()` helper (declare `bool Binding::is_risky()` in the same header only if the orchestrator approves; otherwise expose `static bool is_risky_mouse(int)` in binding.cpp's header `platform/binding_util.h`).
   * `describe()` is user-facing: `Mouse 4 (Back)`, `Mouse 5 (Forward)`, `Middle click`, `Ctrl+Shift+Space`, `Right Alt`, `F13`, `Numpad 5`. Use `Cmd` for meta on macOS builds (`#ifdef __APPLE__`), `Win` on Windows, `Super` elsewhere.
2. `Config`: add `std::string ptt_bindings = "mouse:x1"`; load/save under `push_to_talk.bindings`; on load, if `bindings` is absent but legacy `button` exists, migrate (`xbutton1`->`mouse:x1`, `xbutton2`->`mouse:x2`, `both`->`mouse:x1|mouse:x2`). Keep writing legacy `button` for one release so older builds still read the file. `suppress_default_action` stays the default for `Binding::suppress` (set on parsed bindings by the caller; keep `suppress` out of the string form).
3. Tests (portable, headless): round trips for every key class, aliases, invalid input, list parsing (`a|b`, empty parts skipped), describe strings, config migration from old JSON, config round trip.

## Acceptance
* `vc_tests` and `vc_portable_tests` pass on Windows; `portable.yml` green on Linux/macOS.
* No platform headers in `binding.cpp`.
* Merge-ready within the first hour of the project: keep the diff small.
