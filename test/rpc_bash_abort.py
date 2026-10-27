#!/usr/bin/env python3
"""Verify abort_bash cancels a running RPC bash command."""

import json
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time


def fail(message):
    print(f"rpc_bash_abort: {message}", file=sys.stderr)
    raise SystemExit(1)


def main():
    if len(sys.argv) != 2:
        fail("usage: rpc_bash_abort.py /path/to/tau")
    tau = sys.argv[1]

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
                "faux/faux",
                "--faux-text",
                "bash abort",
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

        def read_until(predicate, timeout=10.0):
            seen = []
            deadline = time.monotonic() + timeout
            while True:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    fail(
                        f"timeout waiting for {predicate!r} after {len(seen)} events: "
                        f"{seen[-3:]!r}"
                    )
                try:
                    line = lines.get(timeout=remaining)
                except queue.Empty:
                    fail(
                        f"timeout waiting for {predicate!r} after {len(seen)} events: "
                        f"{seen[-3:]!r}"
                    )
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
            send(
                {
                    "id": "bash",
                    "type": "bash",
                    "command": "printf started; sleep 5; printf done",
                }
            )
            read_until(
                lambda obj: obj.get("type") == "bash_execution_update"
                and obj.get("id") == "bash"
                and "started" in obj.get("delta", "")
            )
            send({"id": "abort", "type": "abort_bash"})
            events = read_until(
                lambda obj: obj.get("id") == "abort" and obj.get("type") == "response"
            )
            bash_response = next(
                (obj for obj in events if obj.get("id") == "bash"), None
            )
            abort_response = events[-1]
            if bash_response is None:
                fail("bash response missing after abort")
            data = bash_response.get("data", {})
            if not bash_response.get("success"):
                fail(f"bash response was not successful: {bash_response!r}")
            if data.get("cancelled") is not True:
                fail(f"bash was not cancelled: {data!r}")
            if "exitCode" in data:
                fail(f"cancelled bash reported exitCode: {data!r}")
            if "started" not in data.get("output", ""):
                fail(f"cancelled bash lost partial output: {data!r}")
            if "done" in data.get("output", ""):
                fail(f"cancelled bash ran to completion: {data!r}")
            if not abort_response.get("success"):
                fail(f"abort_bash failed: {abort_response!r}")

            send({"id": "messages", "type": "get_messages"})
            messages = read_until(
                lambda obj: obj.get("id") == "messages"
                and obj.get("type") == "response"
            )[-1]
            entries = messages.get("data", {}).get("messages", [])
            if not entries:
                fail("get_messages returned no entries")
            last = entries[-1]
            if last.get("role") != "bashExecution":
                fail(f"last message is not bashExecution: {last!r}")
            if last.get("cancelled") is not True:
                fail(f"recorded bashExecution was not cancelled: {last!r}")
            if "exitCode" in last:
                fail(f"recorded cancelled bashExecution has exitCode: {last!r}")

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

    print("rpc_bash_abort: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
