# tau

Port of [pi](https://github.com/earendil-works/pi) to C99.

Status: M0 complete. The current binary only exposes `--version` and `--help`;
the agent, providers, sessions, and RPC arrive in M1-M5.

Initial scope is non-interactive: `--print`, `--mode json`, RPC, and the
embedded C API. The interactive TUI is deferred.

- Port plan: [docs/PORT-PLAN.md](docs/PORT-PLAN.md)
- Immediate action plan: [PLAN-1.md](PLAN-1.md)
- Work summary: [RESUMEN-1.md](RESUMEN-1.md)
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

Requirements: a C99 compiler and CMake 3.20+. `libcurl` is not needed until M1.

## Layout

- `src/core/` — errors, strings, buffers, vectors, maps, arenas, JSON, UTF-8,
  logging.
- `src/platform/posix/` — time, filesystem, paths, process queries.
- `src/cli/` — CLI entry point.
- `test/` — CTest suites and shared assertions.
- `third_party/` — pinned `yyjson` and `utf8proc`.
- `docs/` — port plan.
