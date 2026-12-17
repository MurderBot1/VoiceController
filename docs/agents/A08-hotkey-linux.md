# A08 - hotkey-linux

**Mission:** `platform::HotkeyListener` for Linux: **X11 (XInput2 raw events + XGrabKey/XGrabButton for suppression)** and an **evdev** backend for Wayland and X11-less sessions.

**Owns:** `src/linux/hotkey_x11.cpp`, `src/linux/hotkey_evdev.cpp`, `src/linux/hotkey_linux.cpp` (factory + backend choice), `cmake/modules/hotkey_linux.cmake`, `tests/unix/test_hotkey_linux.cpp`.
**Do not touch:** `hotkey.h`; reuse the shared `BindingMatcher` (A02's `src/platform/binding_matcher.h`, same interim rule as A07).
**Depends on:** A01.

## Deliverables
1. Backend selection at runtime: `XDG_SESSION_TYPE`/`WAYLAND_DISPLAY`/`DISPLAY` -> X11 if an X server (incl. XWayland) is reachable and the compositor is X11; otherwise evdev. Env override `VC_HOTKEY_BACKEND=x11|evdev` for debugging.
2. **X11:** `XInput2` raw key/button events (`XI_RawKeyPress/Release`, `XI_RawButtonPress/Release`) for detection (works while any window is focused, no suppression); when a binding has `suppress=true` additionally `XGrabKey`/`XGrabButton` the exact key/button (+ lock-mask combinations: NumLock/CapsLock/ScrollLock) on the root window and `XAllowEvents` passthrough on replay. X11 keycode <-> canonical name via `XkbKeycodeToKeysym`/`XKeysymToString` mapped to the canonical table. Mouse buttons 8/9 = x1/x2, 2 = middle. Handle `XErrorHandler` for grab conflicts (report "key already grabbed by another app").
3. **evdev:** open `/dev/input/event*` devices that have `EV_KEY` (hotplug via `inotify` on `/dev/input`), read with `epoll`; map `KEY_*`/`BTN_*` codes to canonical names (`BTN_SIDE`=x1, `BTN_EXTRA`=x2, `BTN_MIDDLE`); suppression via `EVIOCGRAB` is **not** used (it would steal all input) - instead, when `suppress` is requested on evdev, create a `uinput` passthrough device only if the user opted in (`VC_EVDEV_SUPPRESS=1`), otherwise document that suppression is unavailable. `permission_problem()` explains: add the user to the `input` group (`sudo usermod -aG input $USER`, re-login) or install the udev rule shipped in `packaging/linux/99-voicecontroller.rules` (write this file); detect `EACCES`.
4. `capture`, `replay` (XTest on X11; `uinput` or error on Wayland), `set_bindings`, matcher semantics as `hotkey.h` / A02.
5. Tests (CI ubuntu): keycode<->name table round trips, evdev code mapping, backend selection logic with injected env, and a real X11 integration test under **Xvfb** (`xvfb-run`) using XTest to inject keys and assert callbacks (add `xvfb`/`libxtst-dev` etc. to the CI package list through `unix-app.yml` coordination with A13 - ask the orchestrator).

## Manual QA (human)
X11 desktop and a Wayland desktop (GNOME and KDE): bind `key:f13`, `mouse:x1`, `key:ctrl+shift+space`; verify firing, suppression on X11, the permission message on Wayland without `input` group membership.
