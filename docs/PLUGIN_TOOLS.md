# Plugin tools

Plugin tools let you give the assistant new abilities **without recompiling**. A plugin tool is one JSON file in
the tools folder (`%LOCALAPPDATA%\VoiceController\tools` on Windows, `~/Library/Application Support/VoiceController/tools`
on macOS, `~/.local/share/VoiceController/tools` on Linux). Files are loaded at startup and whenever a tool is
created or removed. The format is OS-independent: one manifest can carry a command per operating system, or use a
cross-platform scripting language.

## Manifest

```json
{
  "name": "play_playlist",
  "description": "Open a playlist by name in the default music app.",
  "parameters": {
    "type": "object",
    "properties": { "name": { "type": "string", "description": "Playlist name" } },
    "required": ["name"]
  },
  "tier": "confirm",
  "run": {
    "type": "command",
    "command": {
      "windows": ["explorer.exe", "spotify:search:{{name}}"],
      "macos":   ["open", "spotify:search:{{name}}"],
      "linux":   ["xdg-open", "spotify:search:{{name}}"]
    },
    "timeout_ms": 15000,
    "max_output": 4000
  }
}
```

| Field | Rules |
|---|---|
| `name` | required; `^[a-z][a-z0-9_]{1,39}$`; must not equal a built-in tool name |
| `description` | required; 1-400 chars; what the tool does and when to use it (the model reads this) |
| `parameters` | required; JSON Schema `{"type":"object","properties":{...},"required":[...]}`; property types limited to `string`, `integer`, `number`, `boolean`; at most 10 properties |
| `tier` | `"safe"`, `"moderate"` or `"confirm"` (default **`confirm`**): confirm shows an Allow/Deny prompt before every call |
| `run` | required; see below |
| `version`, `author` | optional strings, informational |

### `run`

Two types. In both, nothing is ever passed through a shell: arguments are separate argv entries.

**`"type": "command"`**: run an external program.
* `command`: an object mapping `windows`, `macos`, `linux` and/or `default` to an **argv array** (`["program", "arg", ...]`).
  The current OS key is used, falling back to `default`; if neither exists the tool is unavailable on this OS and is
  skipped with a notice.
* Placeholders: any array element may contain `{{param}}`; it is replaced by the string form of that parameter's value.
  A placeholder never splits an element (a value with spaces stays one argument). Unknown placeholders are a manifest error.
* `argv[0]` is looked up on `PATH` if it has no directory part.

**`"type": "script"`**: run inline source with a cross-platform interpreter.
* `script.language`: `"python"` (python3, then python), `"node"`, or `"pwsh"` (PowerShell 7+). The interpreter must be installed.
* `script.source`: the program text (max 8000 chars). It is written to a temp file and executed.
* The call arguments are delivered as a **JSON object on stdin**, and as environment variables `VC_ARG_<NAME>` (upper case).
* Whatever the script prints to stdout/stderr is the tool result.

Common `run` fields: `timeout_ms` (default 20000, max 120000), `max_output` (default 4000, max 20000), `cwd` (optional directory).

## Safety model

* Default tier is `confirm`. Tools created by the assistant (the built-in **Create tool** skill) are always saved as
  `confirm` regardless of what the model asked for; only the user can lower the tier by editing the file.
* Creating a tool itself needs the user's approval (the prompt shows the full command / script).
* Plugin tools cannot override built-in tools, and only files in the tools folder are loaded.
* Placeholders are substituted per-argument; there is no shell expansion, globbing or command chaining.

## Examples shipped with the app

See `examples/tools/*.json` in the repository (`open_folder`, `disk_free`, `word_count`).

## Operating-system notes

The manifest format is OS-independent; these are the per-OS details when writing and debugging tools.

* **OS selection for `command`:** `windows` is used on Windows, `macos` on macOS arm64 **and** x86_64, `linux` on
  Linux x86_64 **and** aarch64; if the key for the current OS is absent, `default` is used. There is no arm64/x86_64
  distinction inside a key — if an argv needs a different binary path per architecture, use a script that detects
  `platform.machine()`/`uname -m`, or install a helper on `PATH` under a stable name.
* **`PATH` when the GUI app is launched from the desktop:** on macOS a Finder/LaunchAgent-launched app usually gets a
  minimal `PATH` (`/usr/bin:/bin:/usr/sbin:/sbin`), so Homebrew tools in `/opt/homebrew/bin` or `/usr/local/bin` are not
  found by bare name. On Linux a `.desktop` launch may not include `~/.local/bin` or other shell-profile additions. Use
  absolute paths (e.g. `/opt/homebrew/bin/ffmpeg`) or a first argv element that exists in `/usr/bin` for commands that
  must work from the tray launch. When launched from a terminal the full shell `PATH` is inherited.
* **macOS:**
  * `python3` comes with the Xcode Command Line Tools; `node` and `pwsh` only exist if the user installed them (via
    Homebrew, nvm, Microsoft's installer, ...), and are often not on the minimal GUI `PATH` — use their absolute path.
  * A `command` that drives GUI apps (`osascript`, `open`, `screencapture`, ...) runs as a child of VoiceController:
    macOS TCC attributes prompts to VoiceController, so the relevant permission (Automation/Apple Events,
    Accessibility, Screen Recording) must be granted to VoiceController, and `NSAppleEventsUsageDescription` is
    already in its `Info.plist`.
  * `open` is macOS-only; do not put `xdg-open` in a shared `default` argv.
* **Linux:**
  * `python3` is normally present, `python` often is not; prefer `python` language with `python3` first (already the
    fallback order). `pwsh` is usually absent unless installed manually. Test the interpreter's presence yourself — a
    missing interpreter produces a "not found/not started" error appended to the tool result.
  * Prefer `xdg-open` for URLs/files. For GUI input use `wtype`/`ydotool` on Wayland or `xdotool` on X11 (helpers may
    not be installed; see the README helper list).
  * Scripts are executed from the interpreter's argv with the temp file path; they do not need an executable bit, but
    they do need `TMPDIR` to be writable.
  * Wayland/X11 session differences apply to plugin commands as much as to built-in tools.
* **Windows:**
  * `python` falls back to `py -3` if installed; `node` and `pwsh` (PowerShell 7+) must be installed separately
    (`pwsh` is not the built-in `powershell.exe`).
  * Avoid `cmd /c`, `powershell -Command` and shell wrappers in `command` when parameters contain user text (the
    metacharacter caveat above). Prefer direct executables such as `explorer.exe`.
* **Scripts on all platforms:** the call arguments arrive as a JSON object on stdin and as `VC_ARG_<NAME>` environment
  variables. Use simple snake_case parameter names (`^[a-z][a-z0-9_]*$`) so the `VC_ARG_` names are unambiguous.
  The script's working directory is the app's working directory unless `cwd` is set in `run`. Write results to stdout
  (and diagnostics to stderr); the combined output is returned to the model, truncated to `max_output`.
* **`{{param}}` values** are single argv entries on every OS; no shell quoting is applied, so your program receives the
  exact value (including spaces, quotes and newlines) as one argument. Declare required parameters in `required` and
  validate values inside the script if the target program cannot.
* **Tested in CI:** validation, OS key selection, hostile-value argument separation, non-zero exit and missing-program
  reporting, timeouts, and a `python` script tool are covered headlessly by `tests/test_plugins.cpp` on Windows,
  macOS and Linux (`vc_portable_tests`). `node` and `pwsh` script tools are not exercised in CI and require manual QA on
  machines where those interpreters are installed. Running real plugin commands against desktop apps is also manual QA
  on macOS/Linux (the same helper/permission limitations as built-in tools apply).

## Caveats

* **`cmd /c` re-parses metacharacters.** Placeholders are safe because each value stays one argv entry, but if `argv[0]` is
  `cmd` (or `sh -c`, `powershell -Command`, ...), that program then parses its own command string again and `&`, `|`, `%VAR%`
  or `;` inside a value become live syntax. Prefer direct executables (`explorer.exe`, `open`, `xdg-open`, `python`) and
  pass user text as a separate argument, never inside a shell command string.
* A non-zero exit code or a timeout is appended to the tool result so the model can react; on timeout the process (and its
  child processes) is killed.
* For `python`, `python3` is tried first, then `python` (and `py -3` on Windows).
* Tools with no command for the current OS (and no `default`) are skipped at load time with the notice "not available on this OS".
