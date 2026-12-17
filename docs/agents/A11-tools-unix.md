# A11 - tools-unix

**Mission:** give macOS and Linux the same built-in tools as Windows (names, JSON schemas and tiers **identical**; see `src/tools/apps.cpp`, `system.cpp`, `input_ctrl.cpp`, `files.cpp`, `web.cpp`, `shell.cpp` and the existing portable tools in `src/tools/portable_tools.cpp`). Browser tools are A12.

**Owns:** `src/mac/tools_mac.mm`, `src/linux/tools_linux.cpp`, `src/posix/tools_unix_common.cpp`, `src/tools/builtin_unix.cpp` (registration; replaces the registration lines in `builtin_portable.cpp` for the full app), `cmake/modules/tools.cmake`, `tests/unix/test_tools_unix.cpp`.
**Do not touch:** Windows tool files, tool schemas (copy them from the Windows code so the model sees the same API).

## Tools to deliver (per OS)
| Tool | macOS | Linux |
|---|---|---|
| `open_app`, `close_app` | `open -a`, AppleScript quit | `gtk-launch`/`xdg-open`/`.desktop` lookup; close via `wmctrl -c`/`xdotool`/SIGTERM fallback |
| `list_windows`, `focus_window`, `window_action` (minimize/maximize/restore/snap) | AppleScript/JXA via System Events (or CGWindowList + AX) | X11: `wmctrl`/`xdotool` **or** native `libX11/EWMH`; Wayland: GNOME `gdbus`/KDE `kdotool` best effort, else a clear error message |
| `get_volume`, `set_volume`, `toggle_mute` | `osascript -e 'set volume ...'` | `wpctl`/`pactl`/`amixer` (detect which exists) |
| `media_control` | media key events (CGEvent `NX_KEYTYPE_PLAY` etc.) | `playerctl`, else `xdotool key XF86Audio*` |
| `type_text`, `press_hotkey`, `scroll` | **CGEventPost** (native, needs Accessibility permission) | X11: **XTest**; Wayland: `ydotool`/`wtype` if present, else error |
| `lock_screen` (confirm tier) | `pmset displaysleepnow` or `CGSession -suspend` | `loginctl lock-session` / `xdg-screensaver lock` |
| `get_clipboard`/`set_clipboard` | `pbpaste`/`pbcopy` | `wl-paste`/`wl-copy` or `xclip`/`xsel` |
| `get_system_stats` | `top -l 1`, `vm_stat`, `pmset -g batt` | `/proc` + `upower` |
| `run_shell` | `sh -c`, confirm tier, same read-only auto-approve rules as `run_powershell` (strict allowlist) | same |

## Rules
* Every shell-out uses `platform::run_process` (no shell string building); user text is always a separate argv element.
* A missing helper binary must produce a helpful error ("Install xdotool to enable this on X11") and the tool must still *register* so the model gets a clear message.
* Put pure logic (argv building, output parsing, backend detection) in testable functions; tests use a fake process runner seam (add `platform::set_process_runner_for_tests`, additive, in `process.h` after asking the orchestrator).

## Acceptance
* All tools registered on macOS/Linux with names matching the Windows list (`VoiceController --tool list` equal modulo browser tools).
* Headless tests for argv construction and parsing pass in CI. Manual QA table: each tool on macOS, X11 Linux, Wayland Linux (document which fail and why).
