#!/usr/bin/env python3
"""Exercise extension_ui_request/response over RPC.

The local OpenAI-compatible server asks the model to call the lua_ui tool from
the sample Lua extension. The tool blocks on select/confirm/input/editor, so the
client must answer each extension_ui_request before the tool can continue.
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

    def next_index(self):
        with self.lock:
            index = self.requests
            self.requests += 1
            return index


def make_handler(state):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        wbufsize = 0

        def log_message(self, fmt, *args):
            return

        def do_POST(self):
            length = int(self.headers.get("Content-Length", "0"))
            if length:
                self.rfile.read(length)
            index = state.next_index()
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Connection", "close")
            self.end_headers()
            try:
                if index == 0:
                    chunks = [
                        {
                            "id": "chatcmpl-ui",
                            "choices": [
                                {
                                    "index": 0,
                                    "delta": {"role": "assistant", "content": ""},
                                    "finish_reason": None,
                                }
                            ],
                        },
                        {
                            "id": "chatcmpl-ui",
                            "choices": [
                                {
                                    "index": 0,
                                    "delta": {
                                        "tool_calls": [
                                            {
                                                "index": 0,
                                                "id": "call-ui",
                                                "type": "function",
                                                "function": {"name": "lua_ui", "arguments": ""},
                                            }
                                        ]
                                    },
                                    "finish_reason": None,
                                }
                            ],
                        },
                        {
                            "id": "chatcmpl-ui",
                            "choices": [
                                {
                                    "index": 0,
                                    "delta": {
                                        "tool_calls": [
                                            {"index": 0, "function": {"arguments": "{}"}}
                                        ]
                                    },
                                    "finish_reason": None,
                                }
                            ],
                        },
                        {
                            "id": "chatcmpl-ui",
                            "choices": [
                                {
                                    "index": 0,
                                    "delta": {},
                                    "finish_reason": "tool_calls",
                                }
                            ],
                        },
                        {
                            "id": "chatcmpl-ui",
                            "choices": [],
                            "usage": {"prompt_tokens": 1, "completion_tokens": 1},
                        },
                    ]
                else:
                    chunks = [
                        {
                            "id": "chatcmpl-ui",
                            "choices": [
                                {
                                    "index": 0,
                                    "delta": {"role": "assistant", "content": ""},
                                    "finish_reason": None,
                                }
                            ],
                        },
                        {
                            "id": "chatcmpl-ui",
                            "choices": [
                                {
                                    "index": 0,
                                    "delta": {"content": "ui complete"},
                                    "finish_reason": None,
                                }
                            ],
                        },
                        {
                            "id": "chatcmpl-ui",
                            "choices": [
                                {
                                    "index": 0,
                                    "delta": {},
                                    "finish_reason": "stop",
                                }
                            ],
                        },
                        {
                            "id": "chatcmpl-ui",
                            "choices": [],
                            "usage": {"prompt_tokens": 1, "completion_tokens": 1},
                        },
                    ]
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
            rpc.send({"id": "prompt", "type": "prompt", "message": "run the ui tool"})
            events = rpc.read_until(
                lambda obj: obj.get("type") == "extension_ui_request"
                and obj.get("method") == "select"
            )
            select = events[-1]
            check(select.get("title") == "Pick", f"bad select title: {select!r}")
            check(select.get("options") == ["one", "two"], f"bad select options: {select!r}")
            rpc.send(
                {
                    "type": "extension_ui_response",
                    "id": select["id"],
                    "value": "two",
                }
            )

            events = rpc.read_until(
                lambda obj: obj.get("type") == "extension_ui_request"
                and obj.get("method") == "confirm"
            )
            confirm = events[-1]
            check(confirm.get("title") == "Continue?", f"bad confirm title: {confirm!r}")
            check(confirm.get("message") == "Confirm", f"bad confirm message: {confirm!r}")
            rpc.send(
                {
                    "type": "extension_ui_response",
                    "id": confirm["id"],
                    "confirmed": True,
                }
            )

            events = rpc.read_until(
                lambda obj: obj.get("type") == "extension_ui_request"
                and obj.get("method") == "input"
            )
            input_request = events[-1]
            check(input_request.get("title") == "Name", f"bad input title: {input_request!r}")
            check(
                input_request.get("placeholder") == "placeholder",
                f"bad input placeholder: {input_request!r}",
            )
            rpc.send(
                {
                    "type": "extension_ui_response",
                    "id": input_request["id"],
                    "value": "Alice",
                }
            )

            events = rpc.read_until(
                lambda obj: obj.get("type") == "extension_ui_request"
                and obj.get("method") == "editor"
            )
            editor = events[-1]
            check(editor.get("title") == "Edit", f"bad editor title: {editor!r}")
            check(editor.get("prefill") == "prefill", f"bad editor prefill: {editor!r}")
            rpc.send(
                {
                    "type": "extension_ui_response",
                    "id": editor["id"],
                    "value": "edited",
                }
            )

            events = rpc.read_until(
                lambda obj: obj.get("type") == "extension_ui_request"
                and obj.get("method") == "select"
                and obj.get("title") == "Timeout"
            )
            timeout_request = events[-1]
            check(
                timeout_request.get("timeout") == 200,
                f"bad timeout request: {timeout_request!r}",
            )
            # Deliberately do not answer: the request must cancel on timeout and
            # the tool must continue with nil.

            events = rpc.read_until(
                lambda obj: obj.get("type") == "extension_ui_request"
                and obj.get("method") == "set_editor_text"
            )
            methods = {
                obj.get("method")
                for obj in events
                if obj.get("type") == "extension_ui_request"
            }
            for method in (
                "notify",
                "setStatus",
                "setWidget",
                "setTitle",
                "set_editor_text",
            ):
                check(method in methods, f"missing {method} request: {events!r}")
            notify = next(
                obj
                for obj in events
                if obj.get("type") == "extension_ui_request"
                and obj.get("method") == "notify"
            )
            check(notify.get("notifyType") == "warning", f"bad notify type: {notify!r}")
            widget = next(
                obj
                for obj in events
                if obj.get("type") == "extension_ui_request"
                and obj.get("method") == "setWidget"
            )
            check(widget.get("widgetLines") == ["a", "b"], f"bad widget lines: {widget!r}")
            check(
                widget.get("widgetPlacement") == "aboveEditor",
                f"bad widget placement: {widget!r}",
            )
            status = next(
                obj
                for obj in events
                if obj.get("type") == "extension_ui_request"
                and obj.get("method") == "setStatus"
            )
            check(status.get("statusText") == "ready", f"bad status text: {status!r}")

            events = rpc.read_until(lambda obj: obj.get("type") == "agent_settled")
            settled = events[-1]
            check(settled.get("aborted") is False, f"run aborted: {settled!r}")
            tool_results = [
                obj
                for obj in rpc.seen
                if obj.get("type") == "tool_execution_end"
                and obj.get("toolName") == "lua_ui"
            ]
            check(tool_results, "missing lua_ui tool result")
            result = tool_results[-1].get("result", {})
            texts = [
                part.get("text", "")
                for part in result.get("content", [])
                if part.get("type") == "text"
            ]
            check(
                "".join(texts) == "true:two:true:Alice:edited:nil",
                f"unexpected tool result: {result!r}",
            )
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

    print("rpc_extension_ui: ok")
    return 0


def main():
    if len(sys.argv) != 2:
        print("usage: rpc_extension_ui.py /path/to/tau", file=sys.stderr)
        return 2
    try:
        return run(sys.argv[1])
    except Failure as exc:
        print(f"rpc_extension_ui: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
