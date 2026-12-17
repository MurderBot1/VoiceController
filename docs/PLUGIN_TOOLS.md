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

## Caveats

* **`cmd /c` re-parses metacharacters.** Placeholders are safe because each value stays one argv entry, but if `argv[0]` is
  `cmd` (or `sh -c`, `powershell -Command`, ...), that program then parses its own command string again and `&`, `|`, `%VAR%`
  or `;` inside a value become live syntax. Prefer direct executables (`explorer.exe`, `open`, `xdg-open`, `python`) and
  pass user text as a separate argument, never inside a shell command string.
* A non-zero exit code or a timeout is appended to the tool result so the model can react; on timeout the process (and its
  child processes) is killed.
* For `python`, `python3` is tried first, then `python` (and `py -3` on Windows).
* Tools with no command for the current OS (and no `default`) are skipped at load time with the notice "not available on this OS".
