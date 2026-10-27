#!/usr/bin/env python3
"""Small external RPC client used as an interoperability test for tau."""

import json
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time


def fail(message):
    print(f"rpc_client: {message}", file=sys.stderr)
    raise SystemExit(1)


def check_backpressure(tau, project, env):
    """Write more output than a pipe buffer holds before reading it."""
    count = 300
    proc = subprocess.Popen(
        [
            tau,
            "--mode",
            "rpc",
            "--no-session",
            "--model",
            "faux/faux",
            "--faux-text",
            "python client",
        ],
        cwd=project,
        env=env,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if proc.stdin is None:
        fail("backpressure probe could not create stdin")
    try:
        for index in range(count):
            proc.stdin.write(
                json.dumps({"id": f"bp{index}", "type": "get_state"}) + "\n"
            )
        proc.stdin.flush()
        proc.stdin.close()
        # Let the child fill the stdout pipe and block in write_line().
        time.sleep(0.2)
        out, err = proc.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
        fail("tau did not drain backpressured stdout")
    except BrokenPipeError:
        fail("tau exited before the backpressure probe finished")
    if proc.returncode != 0:
        fail(f"backpressure probe exited with status {proc.returncode}: {err!r}")
    responses = 0
    for line in out.splitlines():
        try:
            obj = json.loads(line)
        except json.JSONDecodeError:
            fail(f"backpressure probe produced invalid JSON: {line!r}")
        if obj.get("type") == "response" and obj.get("command") == "get_state":
            responses += 1
    if responses != count:
        fail(f"backpressure probe returned {responses} of {count} responses")
    if err:
        fail(f"backpressure probe wrote stderr: {err!r}")


def main():
    if len(sys.argv) != 2:
        fail("usage: rpc_client.py /path/to/tau")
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
                "python client",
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
            send({"id": "state", "type": "get_state"})
            state = read_until(lambda obj: obj.get("id") == "state")
            if not state[-1].get("success"):
                fail("get_state failed")

            send({"id": "p", "type": "prompt", "message": "hello"})
            prompt_events = read_until(
                lambda obj: obj.get("type") == "agent_settled"
            )
            prompt_response = next(
                (obj for obj in prompt_events if obj.get("id") == "p"), None
            )
            if prompt_response is None or not prompt_response.get("success"):
                fail("prompt response missing or unsuccessful")
            if prompt_response.get("data", {}).get("disposition") != "started":
                fail("prompt response disposition is not started")
            settled = next(
                obj for obj in prompt_events if obj.get("type") == "agent_settled"
            )
            if settled.get("aborted") is not False:
                fail("agent_settled reported aborted")

            response_index = prompt_events.index(prompt_response)
            start_index = next(
                (
                    index
                    for index, obj in enumerate(prompt_events)
                    if obj.get("type") == "agent_start"
                ),
                None,
            )
            settled_index = prompt_events.index(settled)
            if start_index is None or response_index >= start_index:
                fail("prompt response did not precede agent_start")
            if response_index >= settled_index:
                fail("prompt response did not precede agent_settled")

            send({"id": "messages", "type": "get_messages"})
            messages = read_until(lambda obj: obj.get("id") == "messages")[-1]
            roles = [
                message.get("role")
                for message in messages.get("data", {}).get("messages", [])
            ]
            if roles != ["user", "assistant"]:
                fail(f"unexpected message roles: {roles!r}")

            send({"id": "last", "type": "get_last_assistant_text"})
            last = read_until(lambda obj: obj.get("id") == "last")[-1]
            if last.get("data", {}).get("text") != "python client":
                fail("unexpected last assistant text")

            send(
                {
                    "id": "bash",
                    "type": "bash",
                    "command": "printf 'py'",
                }
            )
            bash = read_until(
                lambda obj: obj.get("id") == "bash"
                and obj.get("type") == "response"
            )[-1]
            if not bash.get("success") or bash.get("data", {}).get("output") != "py":
                fail("bash command failed")

            if proc.stdin is not None:
                proc.stdin.close()
            try:
                status = proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                fail("tau did not exit after stdin EOF")
            if status != 0:
                fail(f"tau exited with status {status}")

            closed = subprocess.Popen(
                [
                    tau,
                    "--mode",
                    "rpc",
                    "--no-session",
                    "--model",
                    "faux/faux",
                    "--faux-text",
                    "python client",
                ],
                cwd=project,
                env=env,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            if closed.stdout is None or closed.stdin is None:
                fail("closed-stdout probe could not create pipes")
            closed.stdout.close()
            try:
                closed.stdin.write(
                    json.dumps({"id": "closed", "type": "get_state"}) + "\n"
                )
                closed.stdin.flush()
            except BrokenPipeError:
                fail("tau exited before reading the closed-stdout probe")
            try:
                closed_status = closed.wait(timeout=10)
            except subprocess.TimeoutExpired:
                closed.kill()
                closed.wait()
                fail("tau did not exit after stdout was closed")
            closed_stderr = (
                closed.stderr.read() if closed.stderr is not None else ""
            )
            if closed_status == 0:
                fail("tau reported success after stdout was closed")
            if "stdout" not in closed_stderr.lower():
                fail(f"closed-stdout probe reported: {closed_stderr!r}")
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            stderr = proc.stderr.read() if proc.stderr is not None else ""
            if stderr:
                print(stderr, file=sys.stderr, end="")

    print("rpc_client: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
