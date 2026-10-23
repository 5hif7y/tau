# tau

Port of [pi](https://github.com/earendil-works/pi) to C99.

Status: M2 in progress. The I/O runtime (reactor, streams, HTTP, SSE), core
crypto/encoding helpers, the AI foundation (normalized message/types, model
catalog, API-key resolution, and a deterministic `faux` provider), and the
streaming Anthropic and OpenAI adapters are implemented. `tau models list` is
available. The provider registry, auth-file storage, `--print`, the agent,
sessions, and RPC are still in progress.

Initial scope is non-interactive: `--print`, `--mode json`, RPC, and the
embedded C API. The interactive TUI is deferred.

- Port plan: [docs/PORT-PLAN.md](docs/PORT-PLAN.md)
- Immediate action plan: [PLAN-1.md](PLAN-1.md)
- Work summaries: [RESUMEN-1.md](RESUMEN-1.md), [RESUMEN-2.md](RESUMEN-2.md)
- Source reference: `../pi` (TypeScript, commit `42cb822f1`)
- Target compatibility: session JSONL v3, RPC/JSON event protocol, CLI behavior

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

Requirements:

- A C99 compiler and CMake 3.20+.
- `libcurl` development headers (M1+). On Debian/Ubuntu:
  `libcurl4-openssl-dev`. On macOS, use the Homebrew `curl` formula if the
  system SDK headers are unavailable.

## Layout

- `src/core/` — errors, strings, buffers, vectors, maps, arenas, JSON, UTF-8,
  logging, reactor (`sched`), streams (`stream`), HTTP (`http`), SSE (`sse`),
  SHA-256, base64, and UUID.
- `src/ai/` — normalized AI messages/content/events, model catalog and parser,
  API-key resolution, the deterministic `faux` provider, and the streaming
  Anthropic Messages and OpenAI Chat Completions adapters.
- `src/platform/posix/` — time, filesystem, paths, process queries, and random
  bytes.
- `src/cli/` — CLI entry point and `tau models list`.
- `test/` — CTest suites, shared assertions, and the local HTTP test server.
- `third_party/` — pinned `yyjson` and `utf8proc`.
- `docs/` — port plan.

## Current verification

30 CTest tests pass in Debug GCC, Release GCC, Debug Clang, and
Clang ASan/UBSan+LSan. Tests use only local `127.0.0.1` servers and never
contact external networks.
