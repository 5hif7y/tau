# tau

Port of [pi](https://github.com/earendil-works/pi) to C99.

Status: M2, M3, M4, and M5 are complete for the initial non-interactive scope;
M8 is closed for that scope with the C/Lua extension host, UI, commands, Lua
isolation, and MCP stdio/HTTP with tools and resources. `--mode rpc` now provides a
JSONL command/event
loop for prompts (including base64 image attachments normalized to each
model's inline limits), session creation/switching/forking/cloning, naming,
entries/tree inspection, stats, compaction, model and thinking-level switching,
queue modes, command discovery, `bash` execution, and HTML session export.
During a prompt, the RPC loop accepts `steer`, `follow_up`, `abort`,
`clear_queue`, and `prompt` with `streamingBehavior`; `abort_bash` cancels a
running RPC `bash`. Other commands are deferred until the run settles. The
stable embedded C API is available in `include/tau/` as an opaque `tau_client`
with install/export support, steering/follow-up queues, prompt images, custom
providers, and a typed message view that includes image blocks. All seven
built-in coding tools (`read`, `write`, `edit`, `ls`,
`find`, `grep`, and `bash`) are implemented, along with the M8 extension
host: a versioned C ABI, optional Lua 5.4 scripts, `--extension <path>` loading,
extension tools exposed to the agent, extension commands invoked as `/<name>`,
and `extension_ui_*` dialogs/notifications over RPC. The MCP client supports
stdio and streamable HTTP servers, pi-compatible `mcp.json` configuration,
`${ENV}`/`$ENV`/`$$`/`!cmd` expansion in environment and headers, sanitized
`mcp__<server>__<tool>` names, resources, and `--no-mcp`. There is no OAuth,
`tool_search`, or codemode/QuickJS support. The JSONL v3 session core
(branch/fork/clone, storage discovery, session CLI flags, and v1/v2 migration),
automatic and manual context compaction, session usage/cost totals, project
trust, skill discovery and `/skill:name` expansion, prompt-template discovery
and expansion, `custom_message`/`branch_summary` context projection, and
`--mode json`. `--print` and `--mode json` accept pi-style `@file` text and image
attachments for the first prompt. The I/O runtime (reactor, streams, HTTP, SSE), core
crypto/encoding helpers, the AI foundation
(normalized message/types, model catalog, API-key resolution, and a
deterministic `faux` provider), the streaming Anthropic, OpenAI Chat
Completions and OpenAI Responses adapters, DeepSeek's OpenAI-compatible
models, provider retries/backoff, the provider registry, auth-file storage,
wire fixtures, and `tau --print` are implemented.
The M3 first pass adds the opaque `Agent`, its loop, tool scheduling,
steering/follow-up queues, hooks, and agent/turn/message events.
`TAU_AGENT_TOOL_PARALLEL` follows pi's scheduling and event order. Synchronous
callbacks still run one at a time; a tool can instead provide `start` and call
`tau_agent_tool_job_complete()` from another thread, which allows real overlap.
A tool marked `TAU_AGENT_TOOL_EXEC_SEQUENTIAL` forces its whole batch to run
sequentially. Tools may also normalize arguments before validation with
`prepare_arguments`; `before_tool_call` may replace the arguments used by
`execute` without revalidation. `transform_context`, `prepare_request`, and
`prepare_next_turn` hooks are available; the latter can append messages and
replace the model, thinking level, tools, and provider-visible context for
subsequent turns. Tool results support ordered text/image parts in addition to
plain text and retained `details_json`. Abort
is cooperative: when called from an agent event callback, the streaming
providers stop at the next SSE event, emit a canceled error, and skip retries.
M3 is closed; synchronous callbacks remain serialized, while the asynchronous
`start`/job API covers real overlap. M4 now has
the seven coding tools, tool allow/deny filtering (`--tools`, `--exclude-tools`,
`--no-tools`), `--print` over the full agent loop, JSONL v3 session
loading/appending/saving, branching and forking, branch extraction, default
session-directory discovery, `--session-dir`, `-c`, `--session-id`, `--fork`,
active-branch history, v1/v2 migration, message and event serialization,
layered settings, `AGENTS.md`/`CLAUDE.md` context discovery, system-prompt
composition, automatic and manual context compaction, session usage/cost
aggregation, project trust gating, skill discovery and expansion,
prompt-template discovery and expansion, and `--mode json`. RPC now covers the
initial command surface, including `bash`, `export_html`, base64 image
attachments on `prompt`/`steer`/`follow_up`, image normalization/resizing, and
idle `steer`/`follow_up` queueing with `queue_update` and `clear_queue`; `bash`
records pi-compatible `bashExecution` entries, streams
`bash_execution_update`, and supports real `abort_bash`. Prompt responses use
pi's preflight timing and `SIGINT`/`SIGTERM`/`SIGHUP` shut the loop down
cleanly. The embedded C API is available in `include/tau/`. An optional
external Python RPC client, a delayed-SSE concurrency test, and dedicated
`bash` abort/context tests exercise the protocol end-to-end. The real pi
`RpcClient` is also exercised through a stdio shim when Node >=22 and pi's
source are available. See [RESUMEN-27.md](RESUMEN-27.md), [RESUMEN-28.md](RESUMEN-28.md),
[RESUMEN-29.md](RESUMEN-29.md), [RESUMEN-30.md](RESUMEN-30.md),
[RESUMEN-31.md](RESUMEN-31.md), [RESUMEN-32.md](RESUMEN-32.md),
[RESUMEN-33.md](RESUMEN-33.md), [RESUMEN-34.md](RESUMEN-34.md),
[RESUMEN-35.md](RESUMEN-35.md), [RESUMEN-36.md](RESUMEN-36.md),
[RESUMEN-37.md](RESUMEN-37.md), [RESUMEN-38.md](RESUMEN-38.md),
[RESUMEN-39.md](RESUMEN-39.md), [RESUMEN-40.md](RESUMEN-40.md),
[RESUMEN-41.md](RESUMEN-41.md), [RESUMEN-42.md](RESUMEN-42.md),
[RESUMEN-43.md](RESUMEN-43.md), [RESUMEN-44.md](RESUMEN-44.md),
[RESUMEN-45.md](RESUMEN-45.md), [RESUMEN-46.md](RESUMEN-46.md),
[RESUMEN-47.md](RESUMEN-47.md), [RESUMEN-48.md](RESUMEN-48.md),
[RESUMEN-49.md](RESUMEN-49.md), [RESUMEN-50.md](RESUMEN-50.md),
[RESUMEN-51.md](RESUMEN-51.md), [RESUMEN-52.md](RESUMEN-52.md),
[RESUMEN-53.md](RESUMEN-53.md), and [RESUMEN-54.md](RESUMEN-54.md). Linux and
macOS compile and pass the full suite
in CI for `6a30ac8`, including the MCP client, async tool jobs, the DeepSeek
provider, and the C/Lua extension host with UI, commands, and Lua
quotas/sandbox. The `openai-responses` provider (M7a) is published in
`d41a94a` and was verified locally; its CI result is pending confirmation.
Reasoning replay for `openai-responses` (paired `rs_*`/`fc_*` items with
`encrypted_content`), Anthropic thinking/`redacted_thinking` replay and fuzzy
model search (`tau models list [query]`, `query` on `get_available_models`)
are published and verified locally; aborting a tool batch now keeps every
`tool_use` paired with a `tool_result`, and errored/aborted turns are not
replayed. CI results are pending confirmation.
Stdout is queued to a bounded 16 MiB in-memory buffer drained by a writer
thread, while stdin is drained by a reader thread into its own queue.

Optional follow-ups, in priority order (tracked transparently in
[TODO.md](TODO.md)):

1. DeepSeek is complete and Ollama/llama.cpp are first-class via
   `models.json` (keyless, model listing, per-model limits). Optional polish:
   `GET /v1/models` discovery, real-binary smoke runs, built-in provider
   `baseUrl` overrides and keyless support in the embedded API.
2. Anthropic proxy parity: `cache_control`, beta/custom headers,
   `stop_sequences`, interleaved thinking.
3. Residual audit items: Responses tool-call end-to-end test, local
   `stream_options` with a key, Anthropic signature fallback, DeepSeek smoke.
4. Resume M6 (TUI) and continue M9 (platform hardening).

Azure, OpenRouter/Groq/Together/Fireworks, Google/Vertex, Mistral native,
Bedrock, Codex/ChatGPT, OAuth and Copilot are documented in
[TODO.md](TODO.md) as future work with their extension points; they are not
implemented now.

Initial scope is non-interactive: `--print`, `--mode json`, RPC, and the
embedded C API. The interactive TUI is deferred.

- Port plan: [docs/PORT-PLAN.md](docs/PORT-PLAN.md)
- Immediate action plan: [PLAN-1.md](PLAN-1.md)
- Transparent pending list: [TODO.md](TODO.md)
- Work summaries: [RESUMEN-1.md](RESUMEN-1.md), [RESUMEN-2.md](RESUMEN-2.md),
  [RESUMEN-3.md](RESUMEN-3.md), [RESUMEN-4.md](RESUMEN-4.md),
  [RESUMEN-5.md](RESUMEN-5.md), [RESUMEN-6.md](RESUMEN-6.md),
  [RESUMEN-7.md](RESUMEN-7.md), [RESUMEN-8.md](RESUMEN-8.md),
  [RESUMEN-9.md](RESUMEN-9.md), [RESUMEN-10.md](RESUMEN-10.md),
  [RESUMEN-11.md](RESUMEN-11.md), [RESUMEN-12.md](RESUMEN-12.md),
  [RESUMEN-13.md](RESUMEN-13.md), [RESUMEN-14.md](RESUMEN-14.md),
  [RESUMEN-15.md](RESUMEN-15.md), [RESUMEN-16.md](RESUMEN-16.md),
  [RESUMEN-17.md](RESUMEN-17.md), [RESUMEN-18.md](RESUMEN-18.md),
  [RESUMEN-19.md](RESUMEN-19.md), [RESUMEN-20.md](RESUMEN-20.md),
  [RESUMEN-21.md](RESUMEN-21.md), [RESUMEN-22.md](RESUMEN-22.md),
  [RESUMEN-23.md](RESUMEN-23.md), [RESUMEN-24.md](RESUMEN-24.md),
  [RESUMEN-25.md](RESUMEN-25.md), [RESUMEN-26.md](RESUMEN-26.md),
  [RESUMEN-27.md](RESUMEN-27.md), [RESUMEN-28.md](RESUMEN-28.md),
  [RESUMEN-29.md](RESUMEN-29.md), [RESUMEN-30.md](RESUMEN-30.md),
  [RESUMEN-31.md](RESUMEN-31.md), [RESUMEN-32.md](RESUMEN-32.md),
  [RESUMEN-33.md](RESUMEN-33.md), [RESUMEN-34.md](RESUMEN-34.md),
  [RESUMEN-35.md](RESUMEN-35.md), [RESUMEN-36.md](RESUMEN-36.md),
  [RESUMEN-37.md](RESUMEN-37.md), [RESUMEN-38.md](RESUMEN-38.md),
  [RESUMEN-39.md](RESUMEN-39.md), [RESUMEN-40.md](RESUMEN-40.md),
  [RESUMEN-41.md](RESUMEN-41.md), [RESUMEN-42.md](RESUMEN-42.md),
  [RESUMEN-43.md](RESUMEN-43.md), [RESUMEN-44.md](RESUMEN-44.md),
  [RESUMEN-45.md](RESUMEN-45.md), [RESUMEN-46.md](RESUMEN-46.md),
  [RESUMEN-47.md](RESUMEN-47.md), [RESUMEN-48.md](RESUMEN-48.md),
  [RESUMEN-49.md](RESUMEN-49.md), [RESUMEN-50.md](RESUMEN-50.md),
  [RESUMEN-51.md](RESUMEN-51.md), [RESUMEN-52.md](RESUMEN-52.md),
  [RESUMEN-53.md](RESUMEN-53.md), and [RESUMEN-54.md](RESUMEN-54.md)
- Source reference: `../pi` (TypeScript, commit `42cb822f1`)
- Target compatibility: session JSONL v3 with v1/v2 migration, RPC/JSON event
  protocol, CLI behavior

## Build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/tau --version
```

Sanitizers:

```sh
cmake -S . -B build-san -DTAU_SANITIZE=ON -DCMAKE_C_COMPILER=clang
cmake --build build-san -j
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-san --output-on-failure
```

Install the library, headers, and CMake package:

```sh
cmake --install build --prefix "$HOME/.local"
```

Requirements:

- A C99 compiler and CMake 3.20+.
- `libcurl` development headers (M1+). On Debian/Ubuntu:
  `libcurl4-openssl-dev`. On macOS, use the Homebrew `curl` formula if the
  system SDK headers are unavailable.
- Lua 5.4 development headers are optional for Lua extensions. On Debian/Ubuntu:
  `liblua5.4-dev`. Configure with `-DTAU_WITH_LUA=OFF` to keep the core and C
  extension host without any Lua dependency.
- Python 3 is optional; when found, CMake registers the `cli_rpc_python`
  external-client test plus the concurrency, `bash` abort, and `bash` context
  tests.
- Node >=22 and a sibling `pi` checkout are optional; when both are found, CMake
  registers `cli_rpc_pi_client`. Pass `-DTAU_PI_RPC_CLIENT=<path>` to use a
  different `rpc-client.ts`.

## Usage

```sh
./build/tau models list
./build/tau models list claude
./build/tau --print "hello" --model faux/faux
./build/tau --print --model faux/faux @README.md "summarize this file"
./build/tau --print "hello" --model anthropic/claude-sonnet-4-5
# DeepSeek (requires DEEPSEEK_API_KEY)
./build/tau --print "hello" --model deepseek/deepseek-flash
# Ollama / llama.cpp: declare them in ~/.pi/agent/models.json (see below)
./build/tau models list ollama
./build/tau --print --model ollama/llama3.1 "hello"
./build/tau --print --model llamacpp/local-model "hello"
# Ad-hoc local endpoint, no API key
./build/tau --print --no-auth --model openai/llama3.1 \
  --base-url http://127.0.0.1:11434/v1 "hello"
./build/tau --print --extension ./examples/echo.lua --model faux/faux "hello"
./build/tau --mode json --no-session --model faux/faux "hello"
./build/tau --mode json --session /tmp/session.jsonl --model faux/faux "hello"
./build/tau --compact --session /tmp/session.jsonl --model faux/faux
./build/tau --compact --session /tmp/session.jsonl --model faux/faux "focus on tests"
printf '%s\n' '{"id":"1","type":"get_state"}' \
  '{"id":"2","type":"prompt","message":"hello"}' |
  ./build/tau --mode rpc --session /tmp/rpc-session.jsonl --model faux/faux
```

Arguments beginning with `@` attach a file to the first prompt of `--print` or
`--mode json`. Text files are wrapped as
`<file name="absolute-path">\ncontent\n</file>\n`; images are attached as image
content with the same normalization as RPC. Empty files are skipped, missing
files or directories are fatal, and an image-only prompt is allowed. Supported
image types are detected from the file bytes: PNG/APNG, JPEG/JFIF, GIF, WebP,
and BMP (APNG and JPEG marker `0xff 0xf7` are rejected). RPC clients use the
`images` array instead.

`--print` accepts `--model provider/id[:thinking]`, `--system` /
`--system-prompt`, `--append-system-prompt`, `--no-context-files`,
`--approve`/`-a`, `--no-approve`/`-na`, `--max-tokens`, `--api-key`,
`--no-auth`, and `--base-url`.

Local OpenAI-compatible servers are declared in `models.json`
(`$TAU_CODING_AGENT_DIR/models.json`, fallback `~/.pi/agent/models.json`; a
project `<cwd>/.pi/models.json` needs project trust):

```json
{"providers": {
  "ollama": {"baseUrl": "http://127.0.0.1:11434/v1",
             "api": "openai-completions",
             "models": [{"id": "llama3.1", "contextWindow": 131072,
                         "maxTokens": 8192}]},
  "llamacpp": {"baseUrl": "http://127.0.0.1:8080/v1",
               "api": "openai-completions",
               "models": [{"id": "local-model", "maxTokens": 4096}]}
}}
```

`authHeader` defaults to `false` (keyless); set it to `true` with a literal or
`$ENV` `apiKey` for endpoints that require authentication. `contextWindow`,
`maxTokens`, `reasoning` and `input: ["text","image"]` are honored by
compaction and image normalization. Project `.pi` settings, system prompts, skills, and prompt
templates are loaded only when trusted; `--approve` and `--no-approve` override
the saved decision for one run. Skills are discovered in
`$TAU_CODING_AGENT_DIR/skills` and `<cwd>/.pi/skills`; `--skill <path>` adds a
file or directory and `--no-skills`/`-ns` disables discovery. A leading
`/skill:name args` prompt expands to the skill body plus the optional
arguments. Prompt templates are discovered in
`$TAU_CODING_AGENT_DIR/prompts` and `<cwd>/.pi/prompts`;
`--prompt-template <path>` adds a file or directory and
`--no-prompt-templates`/`-np` disables discovery. A leading `/name args`
prompt expands with `$1`, `$@`, `$ARGUMENTS`, `${N:-default}`, and
`${@:N[:L]}` substitution. `--mode json` accepts the same
model/auth flags plus `--session <path>` and `--no-session`; it emits a JSONL
session header followed by agent events. Settings are read from
`$TAU_CODING_AGENT_DIR/settings.json` (falling back to `~/.pi/agent`) and
`<cwd>/.pi/settings.json`; supported keys are `defaultProvider`,
`defaultModel`, `defaultThinkingLevel`, `defaultTools`, and `compaction`. When the projected
context exceeds the model window minus `compaction.reserveTokens`, `tau`
summarizes older turns before the prompt, appends a `compaction` JSONL entry,
and keeps approximately `compaction.keepRecentTokens` of recent history.
`--compact [instructions]` runs the same summarization manually on the selected
session and exits without sending a prompt; the optional positional text is
used as custom instructions. In `--mode json` it emits
`compaction_start`/`compaction_end` events.
`--mode rpc` reads one JSON command per line from stdin and writes JSONL
responses and agent events to stdout. It accepts the same model, auth, session,
tool, skill, prompt-template, and trust flags as `--mode json`. Implemented
commands include `prompt`, `abort`, `get_state`, `get_messages`,
`get_last_assistant_text`, `get_session_stats`, `get_entries`, `get_tree`,
`get_commands`, `get_available_models`, `set_model`, `cycle_model`,
`new_session`, `switch_session`, `fork`, `clone`, `get_fork_messages`,
`set_session_name`, thinking-level get/set/cycle, steering/follow-up modes,
`clear_queue`, `compact`, `set_auto_compaction`, `set_auto_retry`, `abort_retry`,
`abort_bash`, `bash`, and `export_html`. `prompt`, `steer`, and `follow_up`
accept pi's optional `images` array of base64 `{type:"image", data,
mimeType}` objects. Images are normalized to the active model's inline limits
before they enter the transcript: PNG/JPEG/GIF/WebP within 2000x2000 and
4.5 MiB of base64 payload pass through unchanged, BMP is converted to PNG, and
oversized raster images are resized and re-encoded (PNG first, then JPEG
quality 80 and lower fallbacks). A dimension hint is appended to the user text
when an image is resized; an image that cannot be processed is omitted with a
hint instead of failing the whole prompt. Oversized WebP is always omitted with
a hint: `stb` cannot decode WebP, so resizing it is an accepted limitation.
Images survive queueing, session
persistence, `get_messages`, and event serialization. During a prompt, `steer`, `follow_up`,
`abort`, `clear_queue`, and `prompt` with `streamingBehavior` are handled at
agent event boundaries; every other command, including read-only queries and a
`prompt` without `streamingBehavior`, is deferred until the run settles.
`get_available_models` lists catalog models whose provider has
credentials, plus the current model and `faux`; it accepts an optional
`query` for the same fuzzy filtering as `tau models list [query]`. Model
switches validate
credentials, persist a `model_change` entry, and carry or clamp the thinking
level. Session commands create in-memory sessions when the current session is
in-memory, persist file-backed sessions in the current session directory, and
store display names as `session_info` entries. `switch_session` currently
rejects sessions whose stored cwd differs from the process cwd. The loop exits
cleanly on EOF. The prompt response is sent in preflight. A reader thread
drains stdin into a mutex-protected queue, and a writer thread drains a bounded
16 MiB stdout queue; the main thread remains the sole owner of the agent,
session, providers, and tools. Controls are drained from the agent event
callback, so `abort` is applied at the next event boundary (including during
SSE streaming). A full stdout queue becomes `TAU_ERR_AGAIN`; read errors and
closed stdout become `TAU_ERR_IO`, and a writer failure wakes the RPC loop so
it exits instead of hanging. `bash`
runs in the session cwd, combines stdout/stderr, strips
ANSI/control bytes, normalizes CR, replaces invalid UTF-8, and returns the last
2000 lines or 50 KiB plus `fullOutputPath` when truncated. It streams sanitized
chunks as `bash_execution_update` events, records a pi-compatible
`bashExecution` message, and projects non-excluded entries to user text in the
model context. `excludeFromContext` keeps the entry out of the context but
still returns it from `get_messages`. `abort_bash` kills the process group,
keeps partial output, and records `cancelled:true` without an `exitCode`.
`export_html` writes a self-contained transcript of the active branch with
inline CSS/JavaScript, a light/dark theme toggle, server-side Markdown, session
metadata, model/tool summaries, per-tool renderers for the seven built-in tools,
and `bashExecution` cards. Relative paths resolve against the process cwd and
the default name is `tau-session-<session-basename>.html`. In-memory and
not-yet-written sessions are rejected with the same errors as pi.
`AGENTS.md`/`CLAUDE.md` files are loaded from the agent directory and every
ancestor of the cwd; `SYSTEM.md`/`APPEND_SYSTEM.md` are loaded from `.pi` or the
agent directory. API-key precedence is explicit `--api-key`, then
`~/.pi/agent/auth.json`, then the provider environment variable. `--faux-text`
overrides the deterministic faux response in tests.

## Extensions

`--extension <path>` loads a Lua 5.4 script (`.lua`) or a shared C object
(`.so`/`.dylib`) and registers its tools and commands for the run. The flag is
repeatable. Extension tools participate in `--tools`, `--exclude-tools`, and
`--no-tools`; names that collide with built-in tools are rejected.

A Lua extension returns a table with a `tools` array and/or a `commands` array.
At least one of the two must be present. Each tool provides a name, a
JSON-schema string, and an `execute` function:

```lua
return {
  name = "echo",
  version = "1.0",
  tools = {
    {
      name = "echo",
      description = "Echo the raw arguments",
      parameters = [[{"type":"object","properties":{"text":{"type":"string"}}}]],
      execute = function(args)
        return { text = args.arguments_json }
      end,
    },
  },
}
```

Tool `execute` receives `{ arguments_json, cwd, ui }` and may return a string
or a table with `text`, `error`, `details_json`, and `terminate`. Lua
extensions run in a reduced environment: `io`, `os`, `package`, `debug`,
`coroutine`, `dofile`, `loadfile`, `load`, and `require` are removed, and
`string.dump` is unavailable. `print` writes to stderr, so it cannot corrupt
JSONL or `--print` stdout. The `pcall`/`xpcall` wrappers rethrow CPU-quota
errors instead of letting a script swallow them.

Every Lua state has a memory quota (64 MiB by default) enforced by its own
allocator and a per-load/per-callback instruction quota (50 million
instructions by default). `tau_extension_host_set_lua_limits()` configures both
for subsequently loaded extensions; zero fields select the defaults. Limits
also apply while the script is being loaded. CPU checks run every 1000 VM
instructions, so the instruction quota can overshoot by less than one step.

Commands are invoked from a prompt beginning with `/<name>` and receive
`{ arguments, cwd, ui }`. `arguments` is the text after the command name. A
command returns `nil` when it has handled the invocation without starting a
turn, a string to run that string as the next agent prompt, or a table with an
optional `prompt` and/or `error`:

```lua
commands = {
  {
    name = "review",
    description = "Review the current diff",
    execute = function(args)
      if args.arguments == "" then
        return { error = "usage: /review <path>" }
      end
      args.ui.notify("reviewing " .. args.arguments)
      return "Review " .. args.arguments .. " and report the risky parts."
    end,
  },
}
```

Duplicate command base names are disambiguated in registration order as
`name`, `name:2`, `name:3`, and so on. In `--print`/`--mode json`, a handled
command exits successfully without contacting the provider; a returned prompt
goes through the normal agent path. In RPC, `get_commands` lists extension
commands with `source: "extension"`; a command prompt responds with
`disposition: "handled"` or `"started"`, and command dialogs use the same
`extension_ui_request`/`extension_ui_response` flow as tool dialogs.

The per-call `args.ui` table exposes `available`, `select(title, options,
timeout_ms)`, `confirm(title, message, timeout_ms)`, `input(title, placeholder,
timeout_ms)`, `editor(title, prefill)`, `notify(message, level)`,
`set_status(key, text)`, `set_widget(key, lines, above_editor)`, `set_title(title)`,
and `set_editor_text(text)`. Dialog methods return `nil`/`false` when no client
answers. `timeout_ms == 0` means no timeout. In `--print` and `--mode json`
there is no UI backend, so dialogs cancel immediately and the fire-and-forget
methods are no-ops. RPC emits `extension_ui_request` and waits for a matching
`extension_ui_response` while still dispatching other control commands. UI
closures are valid only during the current tool or command callback.

A C extension includes `<tau/extension.h>`, exports
`tau_extension_init(tau_extension_host *, tau_error *)`, and calls
`tau_extension_host_register_tool()` and/or
`tau_extension_host_register_command()`. The optional
`tau_extension_shutdown(void)` export runs when the host is freed. Tool
callbacks are synchronous and may use `tau_extension_context_update()` for
progress events; command callbacks cannot call `update` and see `aborted` as
always false. Both callbacks receive a context with `cwd` and UI access. UI is
available through `tau_extension_context_ui()`; the embedding application
installs a backend with `tau_extension_host_set_ui()`. Dialog `response->value`
is malloc'd by the backend and owned by the caller; without a backend, dialogs
return cancelled. A command handler fills a
`tau_extension_command_result` with `tau_extension_command_result_set_prompt()`
and/or `tau_extension_command_result_set_error()`. See
`test/fixtures/extensions/sample_c.c` for a minimal example. `dlopen` loading
is available on Linux and macOS; embedded builds can register extensions
statically through `tau_extension_host_load()`.

## MCP

`tau` loads MCP servers for `--print`, `--mode json`, RPC, and the embedded C
API. It supports stdio servers (`command`, `args`, `env`, `cwd`) and streamable
HTTP servers (`type: "http"` or `"streamable-http"`, `url`, `headers`). The
configuration is compatible with pi's `mcpServers` object:

```json
{
  "mcpServers": {
    "local": {
      "command": "my-mcp-server",
      "args": ["--stdio"],
      "env": {"TOKEN": "${MCP_TOKEN}"},
      "timeout": 30
    },
    "remote": {
      "type": "http",
      "url": "https://example.com/mcp",
      "headers": {"Authorization": "Bearer ${MCP_TOKEN}"}
    }
  }
}
```

The global file is `$TAU_CODING_AGENT_DIR/mcp.json` (or
`$PI_CODING_AGENT_DIR/mcp.json`), defaulting to `~/.pi/agent/mcp.json`. The
project file `<cwd>/.pi/mcp.json` is loaded only when the project is trusted.
A project entry with the same name replaces the global entry field by field;
omitted fields keep the global value. Set `enabled` to `false` to keep an entry
but skip it.

`env` and header values expand `${NAME}`, `$NAME`, `$$` (a literal `$`), and
`!command` (the command's stdout, with trailing newlines removed). A missing
variable or a failed command makes that server unavailable with a warning.
`exposure` and `toolExposure` accept `direct`, `hidden`, `deferred`, or
`codemode`; `tau` omits `hidden` tools and exposes every other tool as
`direct`. Wildcards such as `"*": "hidden"` are supported, with an exact match
taking precedence. There is no OAuth or `tool_search` support, and codemode is
not implemented.

Tools are named `mcp__<server>__<tool>`. Characters outside
`[A-Za-z0-9_]` become `_`; names longer than 64 characters, or names that
collide after sanitizing, keep a SHA-256-derived suffix. When at least one
connected server advertises `resources`, `tau` also adds
`list_mcp_resources`, `list_mcp_resource_templates`, and `read_mcp_resource`.
Resource output is returned as JSON text; text resources are also returned as
text blocks, and base64 images become image blocks. MCP tools participate in
`--tools` and `--exclude-tools` by their `mcp__...` names. `--no-mcp` skips MCP
entirely, while `--no-tools` skips both built-in and MCP loading.

The embedded C API never reads settings or trust implicitly. Set
`tau_client_config.mcp_config_path` to an explicit `mcp.json` file to enable
MCP; leave it `NULL` to disable MCP.

## Embedded C API

The installed package exposes `<tau/tau.h>`, `<tau/extension.h>`, and the
`tau::tau_core` and `tau::tau_ext` CMake targets. `tau_client` owns the agent,
session, built-in tools, and provider state. Config
strings are copied, `tau_error` is caller-owned, and event JSON strings are
borrowed for the duration of the callback.

```c
#include <tau/tau.h>

#include <stdio.h>

static void on_event(const tau_client_event *event, void *ctx) {
	(void)ctx;
	printf("%s %s\n", event->type, event->json);
}

int main(void) {
	tau_client_config config = {0};
	tau_client *client;
	tau_error error;

	config.model = "anthropic/claude-sonnet-4-5";
	config.session_path = "/tmp/tau-session.jsonl";
	config.on_event = on_event;
	client = tau_client_new(&config, &error);
	if (client == NULL) {
		fprintf(stderr, "%s\n", error.message);
		return 1;
	}
	if (tau_client_prompt(client, "hello", &error) == TAU_STATUS_OK) {
		puts(tau_client_last_text(client));
	} else {
		fprintf(stderr, "%s\n", error.message);
	}
	tau_client_free(client);
	return 0;
}
```

A consumer build uses `find_package(tau CONFIG REQUIRED)` and links
`tau::tau_core`; link `tau::tau_ext` as well to use the extension host. Use
`faux/faux` plus `faux_text` for offline tests. The API
runs one prompt at a time, returns the final assistant text, and streams
pi-compatible events as JSON. `tau_client_prompt_images()`,
`tau_client_steer_images()`, and `tau_client_follow_up_images()` accept
`tau_client_image` arrays and apply the same model-limit normalization as RPC;
text may be `NULL` when at least one image is present. From an event callback,
`tau_client_steer()` and `tau_client_follow_up()` queue user messages for the
running prompt; `tau_client_clear_queues()` drops pending messages.
`tau_client_message_count()` and `tau_client_message_at()` expose a read-only
typed view with role, timestamp, content count, image count, and concatenated
text/tool-result text. `tau_client_message_image_at()` returns a borrowed
`tau_client_image_view` for a top-level image or an image inside a tool-result
part. An existing session must have the same cwd as the client.

Set `config.provider_fn` and `config.provider_ctx` to replace catalog provider
and auth lookup with a custom provider. The callback receives a compact JSON
request (`provider`, `model`, `systemPrompt`, `baseUrl`, `apiKey`, `maxTokens`,
optional `temperature`, `thinkingLevel`, `messages`, and `tools`) and fills a
`tau_client_provider_response` with borrowed text, tool calls, stop reason,
usage/cost, and an optional error. It returns 0 on success and nonzero on
failure. The callback is synchronous and returns a complete response; it may
call `response->emit_text(response->emit_ctx, text, len, error)` to stream text
deltas through the normal agent events, but tool-call and thinking deltas are
not streamed.

```c
static int my_provider(void *ctx, const char *request_json,
                       tau_client_provider_response *response, tau_error *error) {
	(void)ctx;
	(void)request_json;
	(void)error;
	response->text = "hello from my provider";
	response->stop_reason = "stop";
	return 0;
}

/* ... */
config.model = "my-provider/my-model";
config.provider_fn = my_provider;
config.provider_ctx = NULL;
```

## Layout

- `src/core/` — errors, strings, buffers, vectors, maps, arenas, JSON, UTF-8,
  logging, reactor (`sched`), streams (`stream`), HTTP (`http`), SSE (`sse`),
  SHA-256, base64, and UUID.
- `src/ai/` — normalized AI messages/content/events, model catalog and parser,
  API-key resolution (env and `auth.json`), the deterministic `faux` provider,
  the provider vtable/registry, provider retry policy, and the streaming
  Anthropic Messages and OpenAI Chat Completions adapters.
- `src/agent/` — agent/tool/event types, the opaque `Agent` state, and the
  loop (provider streaming, sequential/parallel-scheduled tools,
  steering/follow-up, context/request/next-turn hooks, abort, in-flight
  cancellation).
- `src/coding/` — built-in coding tools: `read` (line/byte truncation,
  offset/limit, binary rejection), `write` (parent directories and overwrite),
  `edit` (exact multi-block replacement, unique/non-overlapping matches, BOM
  and CRLF preservation), `ls` (sorted entries, limits), `find` (glob
  patterns, recursive walk, `.git`/`node_modules` skipping), `grep` (POSIX
  regex/literal search, context lines, glob filters, limits), and `bash`
  (combined output, timeout, tail truncation). Also `bash_exec` for RPC shell
  execution (ANSI/control sanitization, 2000-line/50-KiB tail, full-output temp
  file), `export_html` for self-contained active-branch HTML with themes,
  Markdown, metadata, tool renderers, and `bashExecution` cards, `image` for
  MIME sniffing/normalization, PNG/JPEG/GIF/BMP decode, resize, PNG/JPEG
  re-encoding, WebP dimension checks and model-facing hints, `attachments` for
  pi-style `@file` text/image prompt assembly, JSONL v3
  sessions (branching, fork, branch extraction, default-directory discovery,
  recent/ID lookup, session CLI flags, active-branch history, v1/v2 migration),
  automatic and manual context compaction, session usage/cost aggregation,
  project trust gating, skill discovery and expansion, prompt-template
  discovery and expansion, layered settings,
  `AGENTS.md`/`CLAUDE.md` context discovery, system-prompt composition, and
  agent-event JSON serialization.
- `src/platform/posix/` — time, filesystem (including private-mode writes),
  paths, process queries/execution, random bytes, and RPC signal guards.
- `include/tau/` — stable public API: opaque `tau_client`, `tau_status`,
  caller-owned `tau_error`, config, event callback, typed message view with
  borrowed image views, prompt/steer/follow-up images, and version macros.
- `src/ext/` — versioned C extension host (`dlopen` on desktop), optional Lua
  5.4 loader with memory/instruction quotas and a reduced sandbox, and the
  generic UI backend; adapts extension tools to the agent, exposes progress
  updates and `args.ui`, and keeps the core Lua-free when `TAU_WITH_LUA=OFF`.
- `src/mcp/` — MCP client with stdio and streamable HTTP transports,
  pi-compatible config loading/merge/trust, tool naming/exposure, JSON-RPC
  pagination, and tool/resource adapters for the agent.
- `src/api/` — embedded client facade over the agent, session, tools, auth, and
  providers; supports custom provider callbacks, normalizes prompt images,
  persists `message_end` messages, and serializes events.
- `src/cli/` — CLI entry point, `tau models list`, `tau --print`,
  `tau --mode json`, `tau --mode rpc`, and `tau --compact` with session
  selection, tool filtering, project-trust overrides, skill/prompt template
  flags, and `@file` attachments. The RPC loop lives in `rpc.c`.
- `cmake/` — installed `tauConfig.cmake` package with `find_dependency(CURL)`,
  `Threads`, and (when built with Lua) `Lua 5.4 EXACT`.
- `test/` — CTest suites, shared assertions, the local HTTP test server, ported
  SSE fixtures with provenance, C/Lua extension fixtures, the optional Python
  RPC clients (including extension UI), and the optional pi `RpcClient` interop
  test.
- `examples/` — minimal Lua extension examples.
- `third_party/` — pinned `yyjson`, `utf8proc`, and the stb image libraries.
- `docs/` — port plan.

## Current verification

82 base CTest tests pass in Debug GCC, Release GCC, Debug Clang, and
GCC/Clang ASan/UBSan+LSan. When Python 3 and Lua are available, CMake adds
`cli_rpc_python`, `cli_rpc_concurrency`, `cli_rpc_bash_abort`,
`cli_rpc_bash_context`, `cli_rpc_extension_ui`, and
`cli_rpc_extension_commands`, for 88 tests. When Node >=22 and pi's source are
available, CMake also adds `cli_rpc_pi_client`, for 89 tests.
`TAU_WITH_LUA=OFF` builds pass 86 tests. Linux and macOS pass the full suite
in CI for `6a30ac8`, including the MCP, attachment/custom-provider,
async-tool, DeepSeek, stdout-writer, C/Lua extension, extension UI, extension
command, and Lua quota/sandbox slices.
`test_agent` runs 448 checks, `test_coding_tools` runs 248 checks,
`test_session` runs 583 checks, `test_model` runs 99 checks,
`test_events` runs 36 checks, `test_settings` runs 87 checks,
`test_resources` runs 100 checks, `test_compaction` runs 95 checks,
`test_prompts` runs 154 checks, `test_skills` runs 205 checks,
`test_trust` runs 134 checks, `test_usage` runs 154 checks,
`test_bash_exec` runs 53 checks, `test_export_html` runs 132 checks,
`test_signal` runs 11 checks, `test_image` runs 82 checks,
`test_attachments` runs 26 checks, `test_stdout_writer` runs 13 checks,
`test_lua_extension` runs 109 checks, `test_mcp` runs 156 checks,
`test_openai` runs 164 checks, `test_anthropic` runs 178 checks,
`test_openai_responses` runs 199 checks, `test_models_config` runs 75 checks,
and
`test_embedded` runs 188 checks against the public headers only. A staged
install was consumed
by an external
`find_package(tau)` project and ran a faux prompt successfully. The `cli_rpc`
shell test covers the RPC command loop, events, prompt preflight ordering,
compaction, model switching, thinking levels, session
creation/switching/forking/cloning, session names and parent links, command
discovery, idle steering/follow-up queues, image attachments, image resizing
with dimension hints, `clear_queue`, `bash` streaming, `bashExecution`
persistence and `get_messages`,
`excludeFromContext`, `custom_message`/`branch_summary` projection,
`export_html`, error responses, EOF shutdown, and clean SIGTERM shutdown. CLI
attachment tests cover text and image `@file` prompts, JSON MIME output,
missing-file failure, and rejection under RPC. `cli_mcp` verifies that a
configured stdio server starts, `--no-mcp` skips it, and invalid MCP JSON fails
the run. `test/rpc_client.py` spawns
`tau --mode rpc` with the faux provider and checks
`get_state`, prompt response ordering, messages, last text, `bash`, and clean
EOF exit through a separate Python process. It also writes 300 `get_state`
commands before reading, then verifies all 300 responses after the stdout pipe
fills, and closes the child's stdout to verify `tau` exits with an I/O error
instead of dying from `SIGPIPE`. The delayed-SSE `rpc_concurrency.py` test
exercises controls during a prompt and verifies image attachments on live
steering and follow-up messages. `rpc_bash_abort.py` verifies real cancellation
and partial-output recording; `rpc_bash_context.py` verifies that included
`bashExecution` text reaches the provider while excluded text does not.
`rpc_extension_ui.py` runs the Lua `lua_ui` tool against a local
OpenAI-compatible server and checks dialog responses, fire-and-forget requests,
and timeout cancellation. `rpc_extension_commands.py` checks `get_commands`,
prompt-starting and handled commands, command errors, command dialogs, and
abort while a command owns a UI request.
`rpc_pi_client.mjs` runs pi's real `RpcClient` through a stdio shim against
`tau`, using the faux provider for a prompt with an image, stats, and `bash`.
Tests use only local `127.0.0.1` servers and never contact external networks.
