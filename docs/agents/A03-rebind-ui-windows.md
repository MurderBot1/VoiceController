# A03 - rebind-ui-windows

**Mission:** the push-to-talk rebinding UI in the **Windows** Settings window, using the new hotkey listener.

**Owns:** `src/ui/settings.cpp` (Controls card only), `src/ui/theme.cpp` (only if a new button kind is required: a `Chip` kind), `tests/win/test_settings_binding.cpp` if feasible.
**Do not touch:** everything else in settings; `win_hotkey` (A02).
**Depends on:** A01, A02 (A04's `Assistant::hotkeys()` to reach the listener).

## Deliverables
1. Replace the "Push-to-talk button" dropdown with a **Binding control**: chips (custom-drawn like the Skills rows) showing `Binding::describe()`, a **Change** button -> capture mode (`hotkeys().capture(cb)`; the chip text becomes "Press a key or mouse button... (Esc to cancel)"; the callback arrives on another thread: marshal with `ui_post`), a remove (x) per chip, **Add** (max 3), **Reset to default** (`mouse:x1`).
2. Warnings drawn under the control (small red text): plain left/right click ("this would trigger on every click"), an unmodified letter/number/space key when "Block default action" is on ("typing that key will stop working in other apps"), duplicate binding, binding equal to Escape.
3. "Block default action while held" toggle maps to `Binding::suppress` for all bindings.
4. Persist `Config::ptt_bindings`; `App::open_settings`'s save callback re-applies bindings (through `Assistant::apply_config()` after A04). Cancel must cancel an active capture.
5. Settings window keeps its layout (no overflow: the Controls card has room if "HUD position" and "HUD monitor" share a row, as today - re-flow if needed and re-check both themes with screenshots via `--show-settings dark|light`).

## Acceptance
* Screenshots (dark + light) of the control idle, capturing, and with 3 chips.
* Bind `key:f13`, then `mouse:middle`, then `key:ctrl+shift+space`; verify with `PTT released after ...` log lines. Legacy configs (`xbutton1/xbutton2/both`) show the right chips.
