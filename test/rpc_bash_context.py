#!/usr/bin/env python3
"""Verify bashExecution entries are projected into or excluded from context."""

import json
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


def fail(message):
    print(f"rpc_bash_context: {message}", file=sys.stderr)
    raise SystemExit(1)


class State:
    def __init__(self):
        self.lock = threading.Lock()
        self.bodies = []

    def add(self, body):
        with self.lock:
            self.bodies.append(body)


def sse(payload):
    return ("data: " + json.dumps(payload) + "\n\n").encode("utf-8")


def make_handler(state):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        wbufsize = 0

        def log_message(self, fmt, *args):
            return

        def do_POST(self):
            length = int(self.headers.get("Content-Length", "0"))
            body = self.rfile.read(length) if length else b"{}"
            try:
                state.add(json.loads(body))
            except json.JSONDecodeError:
                fail(f"provider received invalid JSON: {body!r}")
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(
                sse(
                    {
                        "id": "chatcmpl-context",
                        "choices": [
                            {
                                "index": 0,
                                "delta": {"role": "assistant", "content": "ok"},
                                "finish_reason": None,
                            }
                        ],
                    }
                )
            )
            self.wfile.write(
                sse(
                    {
                        "id": "chatcmpl-context",
                        "choices": [
                            {
                                "index": 0,
                                "delta": {},
                                "finish_reason": "stop",
                            }
                        ],
                        "usage": {"prompt_tokens": 1, "completion_tokens": 1},
                    }
                )
            )
            self.wfile.write(b"data: [DONE]\n\n")
            self.wfile.flush()
            self.close_connection = True

    return Handler


def main():
    if len(sys.argv) != 2:
        fail("usage: rpc_bash_context.py /path/to/tau")
    tau = sys.argv[1]

    state = State()
    server = ThreadingHTTPServer(("127.0.0.1", 0), make_handler(state))
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base_url = f"http://127.0.0.1:{server.server_address[1]}"

    with tempfile.TemporaryDirectory() as tmp:
        agent = os.path.join(tmp, "agent")
        project = os.path.join(tmp, "project")
        home = os.path.join(tmp, "home")
        os.makedirs(agent)
        os.makedirs(project)
        os.makedirs(home)

        env = os.environ.copy()
        env["HOME"] = home
        env["TAU_CODING_AGENT_DIR"] = agent
        for key in (
            "ANTHROPIC_API_KEY",
            "OPENAI_API_KEY",
            "OPENROUTER_API_KEY",
            "GOOGLE_API_KEY",
            "GROQ_API_KEY",
            "MISTRAL_API_KEY",
            "DEEPSEEK_API_KEY",
            "XAI_API_KEY",
        ):
            env.pop(key, None)

        proc = subprocess.Popen(
            [
                tau,
                "--mode",
                "rpc",
                "--no-session",
                "--model",
                "openai/gpt-4.1",
                "--api-key",
                "dummy",
                "--base-url",
                base_url,
            ],
            cwd=project,
            env=env,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1,
        )
        lines = queue.Queue()

        def read_stdout():
            if proc.stdout is None:
                lines.put(None)
                return
            for line in proc.stdout:
                lines.put(line)
            lines.put(None)

        threading.Thread(target=read_stdout, daemon=True).start()

        def send(command):
            if proc.stdin is None:
                fail("stdin is closed")
            proc.stdin.write(json.dumps(command) + "\n")
            proc.stdin.flush()

        def read_until(predicate, timeout=12.0):
            seen = []
            deadline = time.monotonic() + timeout
            while True:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    fail(f"timeout waiting for {predicate!r}: {seen[-3:]!r}")
                try:
                    line = lines.get(timeout=remaining)
                except queue.Empty:
                    fail(f"timeout waiting for {predicate!r}: {seen[-3:]!r}")
                if line is None:
                    fail("unexpected EOF from tau")
                try:
                    obj = json.loads(line)
                except json.JSONDecodeError:
                    fail(f"invalid JSON from tau: {line!r}")
                seen.append(obj)
                if predicate(obj):
                    return seen

        try:
            send({"id": "included", "type": "bash", "command": "printf included-output"})
            read_until(
                lambda obj: obj.get("id") == "included"
                and obj.get("type") == "response"
            )
            send(
                {
                    "id": "excluded",
                    "type": "bash",
                    "command": "printf excluded-output",
                    "excludeFromContext": True,
                }
            )
            read_until(
                lambda obj: obj.get("id") == "excluded"
                and obj.get("type") == "response"
            )
            send({"id": "prompt", "type": "prompt", "message": "hello"})
            read_until(lambda obj: obj.get("type") == "agent_settled")

            if len(state.bodies) != 1:
                fail(f"expected one provider request, got {len(state.bodies)}")
            request_text = json.dumps(state.bodies[0])
            if "included-output" not in request_text:
                fail("included bashExecution was not projected into context")
            if "Ran `printf included-output`" not in request_text:
                fail("included bashExecution text missing from context")
            if "excluded-output" in request_text:
                fail("excluded bashExecution leaked into context")

            send({"id": "messages", "type": "get_messages"})
            messages = read_until(
                lambda obj: obj.get("id") == "messages"
                and obj.get("type") == "response"
            )[-1]
            entries = messages.get("data", {}).get("messages", [])
            bash_entries = [m for m in entries if m.get("role") == "bashExecution"]
            if len(bash_entries) != 2:
                fail(f"expected two bashExecution entries: {entries!r}")
            if bash_entries[0].get("excludeFromContext") is not False:
                fail(f"included bashExecution has wrong exclusion: {bash_entries[0]!r}")
            if bash_entries[1].get("excludeFromContext") is not True:
                fail(f"excluded bashExecution has wrong exclusion: {bash_entries[1]!r}")

            send({"id": "state", "type": "get_state"})
            state_response = read_until(
                lambda obj: obj.get("id") == "state"
                and obj.get("type") == "response"
            )[-1]
            message_count = state_response.get("data", {}).get("messageCount")
            if message_count != len(entries):
                fail(
                    f"get_state.messageCount {message_count!r} does not match "
                    f"get_messages length {len(entries)}"
                )

            if proc.stdin is not None:
                proc.stdin.close()
            try:
                status = proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                fail("tau did not exit after stdin EOF")
            if status != 0:
                fail(f"tau exited with status {status}")
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            stderr = proc.stderr.read() if proc.stderr is not None else ""
            if stderr:
                print(stderr, file=sys.stderr, end="")
            server.shutdown()
            server.server_close()

    print("rpc_bash_context: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
