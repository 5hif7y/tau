#!/usr/bin/env python3
"""Exercise RPC control commands while a prompt is streaming.

The provider is a tiny local HTTP server that emits SSE chunks with a pause
between them. That gives the RPC loop real event boundaries at which to drain
steer/follow-up/abort/clear_queue commands.
"""

import base64
import json
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


def fixture_base64(name):
    path = os.path.join(os.path.dirname(__file__), "fixtures", "images", name)
    with open(path, "rb") as image:
        return base64.b64encode(image.read()).decode("ascii")


JPG_B64 = fixture_base64("1x1.jpg")
GIF_B64 = fixture_base64("1x1.gif")


class Failure(Exception):
    pass


def check(condition, message):
    if not condition:
        raise Failure(message)


class ProviderState:
    def __init__(self):
        self.lock = threading.Lock()
        self.requests = 0
        self.pause = 0.7

    def next_index(self):
        with self.lock:
            index = self.requests
            self.requests += 1
            return index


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
            if length:
                self.rfile.read(length)
            index = state.next_index()
            text = ["first-reply", "steer-reply", "follow-reply", "extra-reply"][
                min(index, 3)
            ]
            first, second = text[: len(text) // 2], text[len(text) // 2 :]
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Connection", "close")
            self.end_headers()
            try:
                self.wfile.write(
                    sse(
                        {
                            "id": f"chatcmpl-{index}",
                            "choices": [
                                {
                                    "index": 0,
                                    "delta": {"role": "assistant", "content": ""},
                                    "finish_reason": None,
                                }
                            ],
                        }
                    )
                )
                self.wfile.flush()
                time.sleep(0.25)
                self.wfile.write(
                    sse(
                        {
                            "id": f"chatcmpl-{index}",
                            "choices": [
                                {
                                    "index": 0,
                                    "delta": {"content": first},
                                    "finish_reason": None,
                                }
                            ],
                        }
                    )
                )
                self.wfile.flush()
                time.sleep(state.pause)
                self.wfile.write(
                    sse(
                        {
                            "id": f"chatcmpl-{index}",
                            "choices": [
                                {
                                    "index": 0,
                                    "delta": {"content": second},
                                    "finish_reason": None,
                                }
                            ],
                        }
                    )
                )
                self.wfile.write(
                    sse(
                        {
                            "id": f"chatcmpl-{index}",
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
            except (BrokenPipeError, ConnectionResetError):
                pass
            self.close_connection = True

    return Handler


class Rpc:
    def __init__(self, tau, project, env, base_url):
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
                    f"timeout waiting for {predicate!r}; last events: {self.seen[-4:]!r}"
                )
            try:
                line = self.lines.get(timeout=remaining)
            except queue.Empty:
                raise Failure(
                    f"timeout waiting for {predicate!r}; last events: {self.seen[-4:]!r}"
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


def get_messages(rpc):
    rpc.send({"id": "messages", "type": "get_messages"})
    response = response_with_id(rpc.read_until(lambda obj: obj.get("id") == "messages"), "messages")
    return response.get("data", {}).get("messages", [])


def message_texts(messages, role):
    texts = []
    for message in messages:
        if message.get("role") != role:
            continue
        for part in message.get("content", []):
            if part.get("type") == "text":
                texts.append(part.get("text", ""))
    return texts


def message_content(messages, role, text):
    for message in messages:
        if message.get("role") != role:
            continue
        content = message.get("content", [])
        if any(
            part.get("type") == "text" and part.get("text") == text
            for part in content
        ):
            return content
    return []


def wait_assistant_streaming(rpc):
    return rpc.read_until(
        lambda obj: obj.get("type") == "message_start"
        and obj.get("message", {}).get("role") == "assistant"
    )


def wait_settled(rpc):
    events = rpc.read_until(lambda obj: obj.get("type") == "agent_settled")
    return events[-1]


def run(tau):
    state = ProviderState()
    server = ThreadingHTTPServer(("127.0.0.1", 0), make_handler(state))
    server.daemon_threads = True
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    base_url = f"http://127.0.0.1:{server.server_address[1]}"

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

        rpc = Rpc(tau, project, env, base_url)
        closed = False
        try:
            # steer during a stream
            rpc.send({"id": "p1", "type": "prompt", "message": "first prompt"})
            wait_assistant_streaming(rpc)
            rpc.send(
                {
                    "id": "s1",
                    "type": "steer",
                    "message": "queued steer",
                    "images": [
                        {"type": "image", "data": JPG_B64, "mimeType": "image/jpeg"}
                    ],
                }
            )
            events = rpc.read_until(lambda obj: obj.get("id") == "s1")
            check(
                response_with_id(events, "s1").get("data", {}).get("disposition")
                == "queued",
                "steer was not queued",
            )
            check(
                any(
                    obj.get("type") == "queue_update"
                    and obj.get("steering") == ["queued steer"]
                    for obj in events
                ),
                "steer did not emit queue_update",
            )
            check(wait_settled(rpc).get("aborted") is False, "steer run aborted")
            messages = get_messages(rpc)
            check("queued steer" in message_texts(messages, "user"), "steer message missing")
            steer_content = message_content(messages, "user", "queued steer")
            check(
                any(
                    part.get("type") == "image"
                    and part.get("data") == JPG_B64
                    and part.get("mimeType") == "image/jpeg"
                    for part in steer_content
                ),
                f"steer image missing: {steer_content!r}",
            )
            check(
                "steer-reply" in message_texts(messages, "assistant"),
                f"steer reply missing: {message_texts(messages, 'assistant')!r}",
            )

            # follow_up during a stream
            rpc.send({"id": "p2", "type": "prompt", "message": "second prompt"})
            wait_assistant_streaming(rpc)
            rpc.send(
                {
                    "id": "f1",
                    "type": "follow_up",
                    "message": "queued follow",
                    "images": [
                        {"type": "image", "data": GIF_B64, "mimeType": "image/gif"}
                    ],
                }
            )
            events = rpc.read_until(lambda obj: obj.get("id") == "f1")
            check(
                response_with_id(events, "f1").get("data", {}).get("disposition")
                == "queued",
                "follow_up was not queued",
            )
            check(wait_settled(rpc).get("aborted") is False, "follow-up run aborted")
            messages = get_messages(rpc)
            check("queued follow" in message_texts(messages, "user"), "follow-up message missing")
            follow_content = message_content(messages, "user", "queued follow")
            check(
                any(
                    part.get("type") == "image"
                    and part.get("data") == GIF_B64
                    and part.get("mimeType") == "image/gif"
                    for part in follow_content
                ),
                f"follow-up image missing: {follow_content!r}",
            )
            check(
                "follow-reply" in message_texts(messages, "assistant"),
                f"follow-up reply missing: {message_texts(messages, 'assistant')!r}",
            )

            # clear_queue drops a message before it is injected
            rpc.send({"id": "p3", "type": "prompt", "message": "third prompt"})
            wait_assistant_streaming(rpc)
            rpc.send({"id": "s2", "type": "steer", "message": "drop me"})
            rpc.read_until(lambda obj: obj.get("id") == "s2")
            rpc.send({"id": "clear", "type": "clear_queue"})
            events = rpc.read_until(lambda obj: obj.get("id") == "clear")
            cleared = response_with_id(events, "clear")
            check(
                cleared.get("data", {}).get("steering") == ["drop me"],
                "clear_queue did not return the dropped message",
            )
            check(wait_settled(rpc).get("aborted") is False, "clear_queue run aborted")
            messages = get_messages(rpc)
            check("drop me" not in message_texts(messages, "user"), "cleared message was injected")

            # abort during a stream
            rpc.send({"id": "p4", "type": "prompt", "message": "abort prompt"})
            wait_assistant_streaming(rpc)
            rpc.send({"id": "abort", "type": "abort"})
            rpc.read_until(lambda obj: obj.get("id") == "abort")
            settled = wait_settled(rpc)
            check(settled.get("aborted") is True, "abort did not mark the run aborted")

            # prompt with streamingBehavior is queued as a follow-up
            rpc.send({"id": "p5", "type": "prompt", "message": "fifth prompt"})
            wait_assistant_streaming(rpc)
            rpc.send(
                {
                    "id": "p6",
                    "type": "prompt",
                    "message": "queued prompt",
                    "streamingBehavior": "followUp",
                }
            )
            events = rpc.read_until(lambda obj: obj.get("id") == "p6")
            check(
                response_with_id(events, "p6").get("data", {}).get("disposition")
                == "queued",
                "streaming prompt was not queued",
            )
            check(wait_settled(rpc).get("aborted") is False, "queued prompt run aborted")
            messages = get_messages(rpc)
            check("queued prompt" in message_texts(messages, "user"), "queued prompt missing")
            check("extra-reply" in message_texts(messages, "assistant"), "queued prompt reply missing")

            # A prompt without streamingBehavior is deferred until the current
            # run settles, preserving command order (documented divergence).
            rpc.send({"id": "p7", "type": "prompt", "message": "seventh prompt"})
            wait_assistant_streaming(rpc)
            rpc.send({"id": "p8", "type": "prompt", "message": "deferred prompt"})
            settled = wait_settled(rpc)
            check(settled.get("aborted") is False, "deferred prompt run aborted")
            events = rpc.read_until(lambda obj: obj.get("id") == "p8")
            check(
                response_with_id(events, "p8").get("data", {}).get("disposition")
                == "started",
                "deferred prompt did not start after settle",
            )
            check(wait_settled(rpc).get("aborted") is False, "deferred prompt run aborted")
            messages = get_messages(rpc)
            check("deferred prompt" in message_texts(messages, "user"), "deferred prompt missing")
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

    print("rpc_concurrency: ok")
    return 0


def main():
    if len(sys.argv) != 2:
        print("usage: rpc_concurrency.py /path/to/tau", file=sys.stderr)
        return 2
    try:
        return run(sys.argv[1])
    except Failure as exc:
        print(f"rpc_concurrency: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
