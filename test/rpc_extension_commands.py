#!/usr/bin/env python3
"""Exercise extension commands over RPC.

Commands are listed by get_commands and invoked by a prompt beginning with
"/<name>". A command that returns a prompt starts a normal agent run; a command
that returns nothing is reported as handled without contacting the provider.
"""

import json
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


class Failure(Exception):
    pass


def check(condition, message):
    if not condition:
        raise Failure(message)


def sse(payload):
    return ("data: " + json.dumps(payload) + "\n\n").encode("utf-8")


class ProviderState:
    def __init__(self):
        self.lock = threading.Lock()
        self.requests = 0
        self.bodies = []

    def next(self, body):
        with self.lock:
            index = self.requests
            self.requests += 1
            self.bodies.append(body)
            return index


def make_handler(state):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        wbufsize = 0

        def log_message(self, fmt, *args):
            return

        def do_POST(self):
            length = int(self.headers.get("Content-Length", "0"))
            body = self.rfile.read(length).decode("utf-8") if length else ""
            state.next(body)
            chunks = [
                {
                    "id": "chatcmpl-command",
                    "choices": [
                        {
                            "index": 0,
                            "delta": {"role": "assistant", "content": ""},
                            "finish_reason": None,
                        }
                    ],
                },
                {
                    "id": "chatcmpl-command",
                    "choices": [
                        {
                            "index": 0,
                            "delta": {"content": "command complete"},
                            "finish_reason": None,
                        }
                    ],
                },
                {
                    "id": "chatcmpl-command",
                    "choices": [
                        {"index": 0, "delta": {}, "finish_reason": "stop"}
                    ],
                },
                {
                    "id": "chatcmpl-command",
                    "choices": [],
                    "usage": {"prompt_tokens": 1, "completion_tokens": 1},
                },
            ]
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Connection", "close")
            self.end_headers()
            try:
                for chunk in chunks:
                    self.wfile.write(sse(chunk))
                    self.wfile.flush()
                    time.sleep(0.01)
                self.wfile.write(b"data: [DONE]\n\n")
                self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError):
                pass
            self.close_connection = True

    return Handler


class Rpc:
    def __init__(self, tau, project, env, base_url, extension):
        self.proc = subprocess.Popen(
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
                "--extension",
                extension,
            ],
            cwd=project,
            env=env,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1,
        )
        self.lines = queue.Queue()
        self.seen = []
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self):
        if self.proc.stdout is None:
            self.lines.put(None)
            return
        for line in self.proc.stdout:
            self.lines.put(line)
        self.lines.put(None)

    def send(self, command):
        check(self.proc.stdin is not None, "stdin is closed")
        self.proc.stdin.write(json.dumps(command) + "\n")
        self.proc.stdin.flush()

    def read_until(self, predicate, timeout=12.0):
        collected = []
        deadline = time.monotonic() + timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise Failure(
                    f"timeout waiting for {predicate!r}; last events: {self.seen[-6:]!r}"
                )
            try:
                line = self.lines.get(timeout=remaining)
            except queue.Empty:
                raise Failure(
                    f"timeout waiting for {predicate!r}; last events: {self.seen[-6:]!r}"
                )
            if line is None:
                stderr = self.proc.stderr.read() if self.proc.stderr else ""
                raise Failure(f"unexpected EOF from tau: {stderr!r}")
            try:
                obj = json.loads(line)
            except json.JSONDecodeError as exc:
                raise Failure(f"invalid JSON from tau: {line!r}") from exc
            collected.append(obj)
            self.seen.append(obj)
            if predicate(obj):
                return collected

    def close(self):
        if self.proc.stdin is not None:
            self.proc.stdin.close()
        try:
            status = self.proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
            raise Failure("tau did not exit after stdin EOF")
        if status != 0:
            stderr = self.proc.stderr.read() if self.proc.stderr else ""
            raise Failure(f"tau exited with status {status}: {stderr!r}")

    def kill(self):
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()


def response_with_id(collected, ident):
    for obj in collected:
        if obj.get("type") == "response" and obj.get("id") == ident:
            return obj
    raise Failure(f"missing response for {ident!r}: {collected!r}")


def run(tau):
    state = ProviderState()
    server = ThreadingHTTPServer(("127.0.0.1", 0), make_handler(state))
    server.daemon_threads = True
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    base_url = f"http://127.0.0.1:{server.server_address[1]}"

    extension = os.path.join(
        os.path.dirname(__file__), "fixtures", "extensions", "sample.lua"
    )
    with tempfile.TemporaryDirectory() as tmp:
        agent = os.path.join(tmp, "agent")
        project = os.path.join(tmp, "project")
        home = os.path.join(tmp, "home")
        os.makedirs(agent)
        os.makedirs(project)
        os.makedirs(home)
        with open(os.path.join(agent, "settings.json"), "w", encoding="utf-8") as handle:
            json.dump(
                {
                    "defaultProvider": "openai",
                    "defaultModel": "gpt-4.1",
                    "compaction": {"enabled": False},
                },
                handle,
            )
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

        rpc = Rpc(tau, project, env, base_url, extension)
        closed = False
        try:
            rpc.send({"id": "commands", "type": "get_commands"})
            events = rpc.read_until(
                lambda obj: obj.get("type") == "response" and obj.get("id") == "commands"
            )
            response = response_with_id(events, "commands")
            check(response.get("success") is True, f"get_commands failed: {response!r}")
            entries = response.get("data", {}).get("commands", [])
            by_name = {entry.get("name"): entry for entry in entries}
            for name in (
                "lua_cmd",
                "lua_cmd_string",
                "lua_cmd_error",
                "lua_cmd_note",
                "lua_cmd_ui",
            ):
                check(name in by_name, f"missing command {name}: {entries!r}")
                check(
                    by_name[name].get("source") == "extension",
                    f"bad command source: {by_name[name]!r}",
                )

            rpc.send(
                {
                    "id": "command-prompt",
                    "type": "prompt",
                    "message": "/lua_cmd hello",
                }
            )
            events = rpc.read_until(
                lambda obj: obj.get("type") == "response"
                and obj.get("id") == "command-prompt"
            )
            response = response_with_id(events, "command-prompt")
            check(response.get("success") is True, f"command prompt failed: {response!r}")
            check(
                response.get("data", {}).get("disposition") == "started",
                f"unexpected command disposition: {response!r}",
            )
            events = rpc.read_until(lambda obj: obj.get("type") == "agent_settled")
            check(events[-1].get("aborted") is False, f"command run aborted: {events[-1]!r}")
            check(state.requests == 1, f"expected one provider request, got {state.requests}")
            check(
                "lua-cmd:hello:" in state.bodies[0],
                f"command prompt missing from provider body: {state.bodies[0]!r}",
            )

            rpc.send(
                {
                    "id": "command-note",
                    "type": "prompt",
                    "message": "/lua_cmd_note okay",
                }
            )
            events = rpc.read_until(
                lambda obj: obj.get("type") == "response"
                and obj.get("id") == "command-note"
            )
            response = response_with_id(events, "command-note")
            check(response.get("success") is True, f"command note failed: {response!r}")
            check(
                response.get("data", {}).get("disposition") == "handled",
                f"unexpected handled disposition: {response!r}",
            )
            notify = [
                obj
                for obj in rpc.seen
                if obj.get("type") == "extension_ui_request"
                and obj.get("method") == "notify"
            ]
            check(notify, "missing command notify event")
            check(
                notify[-1].get("message") == "lua note okay",
                f"bad command notify: {notify[-1]!r}",
            )
            check(state.requests == 1, "handled command should not call the provider")

            rpc.send(
                {
                    "id": "command-error",
                    "type": "prompt",
                    "message": "/lua_cmd_error",
                }
            )
            events = rpc.read_until(
                lambda obj: obj.get("type") == "response"
                and obj.get("id") == "command-error"
            )
            response = response_with_id(events, "command-error")
            check(response.get("success") is False, f"command error succeeded: {response!r}")
            check(
                "lua command boom" in response.get("error", ""),
                f"bad command error: {response!r}",
            )
            check(state.requests == 1, "failing command should not call the provider")

            rpc.send(
                {
                    "id": "command-ui",
                    "type": "prompt",
                    "message": "/lua_cmd_ui",
                }
            )
            events = rpc.read_until(
                lambda obj: obj.get("type") == "extension_ui_request"
                and obj.get("method") == "select"
                and obj.get("title") == "Command"
            )
            select = events[-1]
            check(select.get("options") == ["one", "two"], f"bad command options: {select!r}")
            rpc.send(
                {
                    "type": "extension_ui_response",
                    "id": select["id"],
                    "value": "two",
                }
            )
            events = rpc.read_until(
                lambda obj: obj.get("type") == "response" and obj.get("id") == "command-ui"
            )
            response = response_with_id(events, "command-ui")
            check(response.get("success") is True, f"command ui failed: {response!r}")
            check(
                response.get("data", {}).get("disposition") == "started",
                f"unexpected command ui disposition: {response!r}",
            )
            rpc.read_until(lambda obj: obj.get("type") == "agent_settled")
            check(state.requests == 2, f"expected two provider requests, got {state.requests}")
            check(
                "selected:two" in state.bodies[1],
                f"command ui prompt missing from provider body: {state.bodies[1]!r}",
            )

            rpc.send(
                {
                    "id": "command-ui-abort",
                    "type": "prompt",
                    "message": "/lua_cmd_ui",
                }
            )
            events = rpc.read_until(
                lambda obj: obj.get("type") == "extension_ui_request"
                and obj.get("method") == "select"
                and obj.get("title") == "Command"
            )
            rpc.send({"id": "abort-ui", "type": "abort"})
            events = rpc.read_until(
                lambda obj: obj.get("type") == "response"
                and obj.get("id") == "command-ui-abort"
            )
            response = response_with_id(events, "command-ui-abort")
            check(response.get("success") is True, f"aborted command failed: {response!r}")
            check(
                response.get("data", {}).get("disposition") == "handled",
                f"aborted command should be handled: {response!r}",
            )
            abort_response = response_with_id(rpc.seen, "abort-ui")
            check(abort_response.get("success") is True, f"abort failed: {abort_response!r}")
            check(state.requests == 2, "aborted command should not call the provider")

            rpc.close()
            closed = True
        finally:
            if not closed:
                rpc.kill()
            server.shutdown()
            server.server_close()
            stderr = rpc.proc.stderr.read() if rpc.proc.stderr else ""
            if stderr:
                print(stderr, file=sys.stderr, end="")

    print("rpc_extension_commands: ok")
    return 0


def main():
    if len(sys.argv) != 2:
        print("usage: rpc_extension_commands.py /path/to/tau", file=sys.stderr)
        return 2
    try:
        return run(sys.argv[1])
    except Failure as exc:
        print(f"rpc_extension_commands: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
