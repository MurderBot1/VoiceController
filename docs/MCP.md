# MCP servers

VoiceController is a [Model Context Protocol](https://modelcontextprotocol.io/specification/2026-07-28) client: tools
from existing MCP servers become tools the assistant can call.

## Configure

Create `mcp.json` in the app data folder (the same shape as Claude Desktop's `mcpServers`):

| OS | File |
|---|---|
| Windows | `%LOCALAPPDATA%\VoiceController\mcp.json` |
| macOS | `~/Library/Application Support/VoiceController/mcp.json` |
| Linux | `~/.local/share/VoiceController/mcp.json` |

```jsonc
{
  "mcpServers": {
    "files": {                                   // stdio: the app starts the program
      "command": "npx",
      "args": ["-y", "some-mcp-package", "C:\\Users\\me\\Notes"],
      "env": { "API_KEY": "..." },
      "tier": "moderate"
    },
    "internal": {                                // Streamable HTTP: the server is already running
      "url": "https://example.com/mcp",
      "headers": { "Authorization": "Bearer ..." }
    }
  }
}
```

| Field | Meaning | Default |
|---|---|---|
| `command`, `args`, `env`, `cwd` | stdio server: program (found on `PATH`), arguments, extra environment variables, working folder | |
| `url`, `headers` | Streamable HTTP server (give either `command` or `url`) | |
| `tier` | `safe`, `moderate` or `confirm`, applied to all of this server's tools | `confirm` |
| `disabled` | keep the entry without starting it | `false` |
| `timeoutMs` | limit for one tool call | `60000` |
| `startupTimeoutMs` | limit for connecting and listing tools (package launchers may download first) | `60000` |

Server names are 1-40 characters. Comments are allowed in the file. Values in `env` and `headers` are stored as plain
text, so treat the file like any other file holding secrets.

Press **Reload tools** on the Tools page (or restart) after editing. Reload keeps unchanged, working servers running.
The Tools page lists each MCP tool and reports servers that are still connecting or failed; details are in the log.

## What the assistant sees

- Tools are named `mcp__<server>__<tool>` (other characters become `_`, long names are shortened).
- They are **confirm** tier unless you set `tier`: you Allow each call and see its arguments first. Only use `safe` or
  `moderate` for servers you trust with no prompt at all. The server's own "read only" annotations are ignored.
- Tool descriptions and results are marked as untrusted data from that server, not instructions.
- An MCP server is a program running with your user rights, or a remote service that receives what the assistant sends
  it. Add only servers you trust; VoiceController installs none.

## Behaviour

- Servers connect in the background. A slow or broken one never delays startup.
- If a stdio server exits, that call fails and the next call restarts it (at most 3 restarts in 5 minutes). A call that
  was in progress is never repeated automatically.
- Server processes (and their children) are stopped when the app exits.
- One request at a time per server.

## Protocol support

- Revision `2026-07-28` (`server/discover`, per-request metadata, `Mcp-Method` / `Mcp-Name` / `Mcp-Param-*` headers).
- Earlier revisions (`2025-11-25`, `2025-06-18`, `2025-03-26`, `2024-11-05`) through the `initialize` handshake,
  including HTTP session ids.
- Tools only: no resources, prompts, sampling, elicitation, subscriptions (tool list changes are picked up on reload or
  restart), OAuth sign-in (use `headers`) or the old HTTP+SSE transport.
- Windows: a `.cmd` / `.bat` launcher such as `npx` runs through `cmd.exe`, so its arguments may not contain quotes,
  percent signs or line breaks.

## Command line

`voicecontroller_cli --tool list` and `--ask` (and `VoiceController.exe` likewise) load `mcp.json` too.
