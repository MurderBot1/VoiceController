#!/usr/bin/env python3
"""Scripted end-to-end check for voicecontroller_cli against a local fake OpenAI-compatible provider.

Usage: python3 tests/unix/e2e_fake_provider.py <path-to-voicecontroller_cli>

Starts an HTTP server on 127.0.0.1 with a random port, points the CLI at it with VC_PROVIDER=custom,
VC_BASE_URL=http://127.0.0.1:<port>/v1, VC_API_KEY and a temporary VC_DATA_DIR, then checks:
  1. `--tool list` prints the tools registered by the portable CLI on this OS.
  2. `--ask ...` drives the agent loop: the fake provider asks for the safe tool `get_system_stats`, the CLI
     runs it and sends the tool result back, then the fake provider answers. The output must contain the tool
     call line and the final answer, and the server must have seen the bearer key and the tool result message.

Uses only the Python standard library. No user config/apps/clipboard are touched: VC_DATA_DIR points at a temp dir
(Windows builds of the CLI ignore VC_DATA_DIR, so the script skips itself there unless VC_E2E_ALLOW_WINDOWS=1).
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

FINAL_ANSWER = "E2E_FAKE_ANSWER: system stats received"

# Tools registered by register_portable_builtin_tools + register_portable_tools on macOS/Linux.
PORTABLE_TOOLS = [
    "open_url", "web_search", "open_app", "get_system_stats", "get_clipboard", "set_clipboard",
    "search_files", "read_file", "write_note", "run_shell", "create_skill",
]
# Tools registered by the CLI on Windows (portable_tools.cpp is a no-op there; the Windows app has its own set).
SKILL_TOOLS = ["create_skill", "create_tool", "delete_tool", "remember", "list_memories", "forget",
               "save_routine", "list_routines", "run_routine", "delete_routine",
               "register_project", "list_projects", "remove_project", "set_project_command", "open_project", "git_status",
               "git_log", "git_pull", "ci_status", "run_project_command"]


def fail(msg):
    print("E2E FAIL: " + msg)
    sys.exit(1)


class Handler(BaseHTTPRequestHandler):
    requests = []

    def log_message(self, fmt, *args):  # keep CI output quiet
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        try:
            body = json.loads(raw.decode("utf-8"))
        except Exception as e:  # noqa: BLE001
            self.send_response(400)
            self.end_headers()
            return
        Handler.requests.append({
            "path": self.path,
            "auth": self.headers.get("Authorization", ""),
            "body": body,
        })
        messages = body.get("messages", [])
        tool_msg = next((m for m in messages if m.get("role") == "tool"), None)
        if tool_msg is None:
            # Step 1: ask the agent to run a harmless, headless-safe tool.
            content = {
                "id": "chatcmpl-e2e-1",
                "object": "chat.completion",
                "choices": [{
                    "index": 0,
                    "finish_reason": "tool_calls",
                    "message": {
                        "role": "assistant",
                        "content": None,
                        "tool_calls": [{
                            "id": "call_e2e_1",
                            "type": "function",
                            "function": {"name": "get_system_stats", "arguments": "{}"},
                        }],
                    },
                }],
            }
        else:
            # Step 2: answer using the tool result.
            content = {
                "id": "chatcmpl-e2e-2",
                "object": "chat.completion",
                "choices": [{
                    "index": 0,
                    "finish_reason": "stop",
                    "message": {"role": "assistant", "content": FINAL_ANSWER},
                }],
            }
        payload = json.dumps(content).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)


def tool_names(output):
    names = []
    for line in output.splitlines():
        line = line.strip()
        if not line:
            continue
        names.append(line.split(" - ", 1)[0].strip())
    return names


def main():
    if len(sys.argv) != 2:
        fail("usage: e2e_fake_provider.py <voicecontroller_cli>")
    cli = sys.argv[1]
    if not os.path.exists(cli):
        fail("CLI binary not found: " + cli)
    if os.name == "nt" and os.environ.get("VC_E2E_ALLOW_WINDOWS") != "1":
        print("E2E SKIP: CLI on Windows ignores VC_DATA_DIR and would read the real user config")
        return

    tmp = tempfile.mkdtemp(prefix="vc_e2e_")
    server = HTTPServer(("127.0.0.1", 0), Handler)
    port = server.server_address[1]
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        env = dict(os.environ)
        env.update({
            "VC_DATA_DIR": tmp,
            "VC_PROVIDER": "custom",
            "VC_MODEL": "e2e-fake-model",
            "VC_BASE_URL": "http://127.0.0.1:%d/v1" % port,
            "VC_API_KEY": "e2e-test-key",
        })

        # 1. --tool list
        r = subprocess.run([cli, "--tool", "list"], capture_output=True, text=True, env=env, timeout=60)
        if r.returncode != 0:
            fail("--tool list exited %d: %s" % (r.returncode, r.stderr.strip()))
        names = tool_names(r.stdout)
        required = SKILL_TOOLS + ([] if os.name == "nt" else PORTABLE_TOOLS)
        missing = [t for t in required if t not in names]
        if missing:
            fail("--tool list is missing %s (got %s)" % (missing, names))
        extra = [t for t in names if t not in required]
        if extra:
            fail("--tool list has unexpected tools %s" % extra)
        if set(names) & {"screenshot", "screen_record"}:  # screen capture is part of the Windows app only
            fail("--tool list offers screen capture in the portable CLI")
        print("E2E tool list ok: %d tools" % len(names))

        # 2. --ask through the agent loop with the fake provider
        r = subprocess.run([cli, "--ask", "what is my system status"], capture_output=True, text=True,
                           env=env, timeout=120)
        out = r.stdout + r.stderr
        if r.returncode != 0:
            fail("--ask exited %d: %s" % (r.returncode, out.strip()))
        if "tool: get_system_stats" not in out:
            fail("--ask output has no tool call line:\n" + out)
        if FINAL_ANSWER not in out:
            fail("--ask output has no final answer:\n" + out)

        if len(Handler.requests) < 2:
            fail("expected 2 provider requests, got %d" % len(Handler.requests))
        first, second = Handler.requests[0], Handler.requests[-1]
        if first["path"] != "/v1/chat/completions":
            fail("unexpected provider path: " + first["path"])
        if first["auth"] != "Bearer e2e-test-key":
            fail("missing/wrong bearer key: %r" % first["auth"])
        if first["body"].get("model") != "e2e-fake-model":
            fail("wrong model in request: %r" % first["body"].get("model"))
        if not first["body"].get("tools"):
            fail("no tools were sent to the provider")
        second_roles = [m.get("role") for m in second["body"].get("messages", [])]
        if "tool" not in second_roles:
            fail("second request did not include the tool result: %r" % second_roles)
        print("E2E fake-provider run ok (%d provider requests, final answer matched)" % len(Handler.requests))
    finally:
        server.shutdown()
        server.server_close()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
