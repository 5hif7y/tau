# RESUMEN-1 - Trabajo realizado

Fecha: 2026-10-23
Repositorio: `/home/shifty/AI-DEV/pi-port/tau`
Referencia de origen: `/home/shifty/AI-DEV/pi-port/pi` (commit `42cb822f1`)

## 1. Pedido original

1. Leer `CLAUDE.md`.
2. Portear `pi` a C99 en el repo `tau`.
3. Primero entregar un plan de port.
4. Reducir el alcance inicial a non-interactive.
5. Implementar el esqueleto CMake, core mínimo, CI y tests (M0).
6. Continuar con el runtime de I/O (M1).

La ambigüedad inicial era "C98"; se aclaró con el usuario: el target es
**C99**.

`CLAUDE.md` pide usar Graphify antes de explorar código. No hay servidor
Graphify/MCP disponible en este entorno, así que se usó el fallback permitido:
inspección directa con `rg`, `find`, `wc`, lectura de docs y código fuente.

## 2. Decisiones tomadas

- Target: **C99 + POSIX.1-2008**, Linux primero, macOS compilando.
- Alcance inicial: **non-interactive** (`--print`, `--mode json`, RPC, API C).
  La TUI (M6) queda diferida.
- Arquitectura: reactor `poll` + `libcurl` multi, máquinas de estado, streams
  con backpressure, errores como valor, arena por request.
- Dependencias: `libcurl` del sistema; `yyjson` y `utf8proc` vendorizados.
- Sin C11 (`stdatomic.h`, `threads.h`): C99 estricto.
- Un solo hilo/reactor para I/O. `pthread` solo en el servidor HTTP de test.
- `pi` es mucho más grande que el núcleo necesario: `durable`, `chord`, `env`,
  `evals`, `telemetry` quedan fuera del alcance inicial.

## 3. Documentación creada

- `README.md`: estado, build, requisitos, layout, alcance.
- `docs/PORT-PLAN.md`: plan completo M0-M9, compatibilidad, arquitectura,
  verificación, riesgos y decisiones abiertas.
- `AGENTS.md`: reglas de C99/POSIX, estilo, ownership, tests, terceros y git.
- `PLAN-1.md`: plan operativo inmediato (actualizado a M2).
- `RESUMEN-1.md`: este documento.
- `third_party/README.md`: versiones, URLs, SHA-256 y licencias.

En `docs/PORT-PLAN.md` quedó registrado:

- Alcance inicial non-interactive (M0-M5).
- M6 (TUI) marcado como DIFERIDO.
- M0 y M1 marcados como COMPLETADOS 2026-10-23.
- El writer de JSON propio se pospone a M4; hasta entonces se usa yyjson.

## 4. Implementación M0

### Core (`src/core/`)

- `err.[ch]`: códigos `tau_err_code`, `tau_err` con dominio y mensaje,
  `tau_err_set`, `tau_err_set_errno`, nombres.
- `str.[ch]`: string dinámico con `len/cap`, append, appendf, reserve, set,
  cstr con NUL garantizado.
- `buf.[ch]`: buffer de bytes con append, reserve y consume.
- `vec.[ch]`: vector dinámico con tamaño de elemento, push/at/clear/reserve.
- `map.[ch]`: hash map de claves string, FNV-1a, open addressing con
  tombstones, rehash, copia de claves, no es dueño de los valores.
- `arena.[ch]`: allocator por bloques con alineación de 16 bytes, reset y
  `tau_arena_strdup`.
- `log.[ch]`: niveles error/warn/info/debug/trace/off, parseo y `TAU_LOG`.
- `json.[ch]`: wrapper de yyjson (parse, get por clave, array len, write,
  roundtrip). Requiere `tau_json_init` o `= {0}`.
- `utf8.[ch]`: validación, conteo de codepoints y decode con utf8proc.

### Platform (`src/platform/`)

- `time.h` + `posix/time.c`: `tau_now_ms`, `tau_now_us`, `tau_sleep_ms`.
- `fs.h` + `posix/fs.c`: read/write file, exists, is_dir, mkdir_p,
  remove_file, temp_dir.
- `path.h` + `posix/path.c`: normalize, join, dirname, basename, is_absolute,
  home, expand_tilde.
- `proc.h` + `posix/proc.c`: pid, cwd, exe.
- `random.h` + `posix/random.c` (M1): bytes desde `/dev/urandom`.

### CLI (`src/cli/main.c`)

- `tau --version` → `tau 0.1.0`.
- `tau --help` / `-h` → usage, exit 0.
- Flag desconocido → usage a stderr, exit 2.

### Terceros

- `yyjson 0.10.0` (`yyjson.c`, `yyjson.h`, licencia MIT).
- `utf8proc 2.9.0` (`utf8proc.c`, `utf8proc.h`, `utf8proc_data.c`, licencia
  MIT).
- Hashes de archivos tarball en `third_party/README.md`.

### Build y CI

- `CMakeLists.txt`: C99, `_POSIX_C_SOURCE=200809L`, warnings estrictos,
  `TAU_SANITIZE`, `TAU_WERROR`, targets `tau_core`, `tau`, `tau_yyjson`,
  `tau_utf8proc`, `tau_test`.
- `test/CMakeLists.txt`: descubre `test_*.c` por glob, registra CTest, tests de
  CLI (`version`, `help`, flag desconocido).
- `.github/workflows/ci.yml`: Linux gcc/clang Debug/Release, macOS clang,
  ASan/UBSan con LeakSanitizer.
- `.gitignore`: builds, objetos, binarios.

## 5. Implementación M1 - runtime de I/O

### Reactor (`src/core/sched.[ch]`)

- `tau_sched_init/free`, `watch/unwatch`, `timer/cancel_timer`, `post`,
  `run`, `stop`.
- `poll` con timeout calculado desde el próximo timer; sin busy-wait.
- Min-heap de timers con cancelación diferida y IDs monotónicos.
- Watchers de fd con generación para no despachar callbacks obsoletos si un
  callback modifica la tabla durante el dispatch.
- Cola de posts FIFO procesada antes de bloquear.
- `tau_sched_run` devuelve `TAU_ERR_STATE` si no hay trabajo pendiente.

### Streams (`src/core/stream.[ch]`)

- FIFO circular acotada de `void *`.
- `push` devuelve `TAU_ERR_AGAIN` cuando está llena; `pop` transfiere
  ownership; `close`, `is_closed`, `len`, `drain`.
- Callback de destrucción para elementos que quedan al liberar.
- `TAU_ERR_AGAIN` agregado a `tau_err_code`.

### HTTP (`src/core/http.[ch]`)

- `libcurl` multi (`CURLM`) integrado con `tau_sched` mediante
  `CURLMOPT_SOCKETFUNCTION` y `CURLMOPT_TIMERFUNCTION`.
- Request: método, URL, headers, body, timeout de conexión/total, redirects,
  user-agent y proxy.
- Callbacks de headers, body streaming y complete; status HTTP y `tau_err`.
- Cancelación y liberación de handles; mapeo de timeout/cancel/IO.
- `CURLOPT_NOSIGNAL` y progreso para cancelación.
- Los handles son caller-owned y deben liberarse antes que el cliente.

### SSE (`src/core/sse.[ch]`)

- Parser incremental con chunks arbitrarios.
- CRLF/LF, comentarios, `event:`, `data:` multilínea, `id:` y `retry:`.
- Límites de línea y evento; flush de evento pendiente en EOF.
- Callbacks opcionales de evento, comentario, retry e id.

### Criptografía/codificación

- `sha256.[ch]`: SHA-256 incremental y helper hex; vectores conocidos.
- `base64.[ch]`: encode/decode estándar con padding, whitespace y unpadded.
- `uuid.[ch]`: UUID v4 con version/variant bits, format y parse; random desde
  `/dev/urandom` sin fallback débil.

### Servidor de test (`test/support/test_server.[ch]`)

- Sockets POSIX en `127.0.0.1`, puerto efímero.
- Respuestas normales y chunked, delays, cierre sin respuesta.
- Captura de método, path y body para asserts.
- Hilo `pthread` solo para el fixture de test.

## 6. Base M2 - pi-ai

- `src/ai/types.[ch]`: roles, contenido normalizado (texto, thinking, imagen,
  tool call, tool result), usage, stop reasons, mensajes y eventos; helpers de
  ownership y nombres compatibles con `pi` (`toolResult`, `toolUse`, etc.).
- `src/ai/model.[ch]`: parser `provider/id[:thinking]` con niveles
  `off/minimal/low/medium/high/xhigh/max`; catálogo embebido inicial de
  Anthropic/OpenAI y lookup por provider/id.
- `src/ai/auth.[ch]`: precedencia clave explícita > variable de entorno;
  mapeo para Anthropic, OpenAI, OpenRouter, Google, Groq, Mistral, DeepSeek y
  xAI. Nunca se loguean secretos.
- `src/ai/faux.[ch]`: proveedor determinista con eventos
  start/text/toolcall/done y modo error; sirve para tests del agente sin red.
- `src/ai/anthropic.[ch]`: adaptador síncrono `POST /v1/messages` con
  `tau_sched`/`tau_http`/`tau_sse`; texto, thinking, tool calls, usage, stop
  reasons, imágenes y tool results en el request, y errores HTTP normalizados.
- `src/ai/openai.[ch]`: adaptador síncrono `POST /chat/completions` con
  `tau_sched`/`tau_http`/`tau_sse`; texto, reasoning, tool calls, usage,
  imágenes y tool results en el request, y errores HTTP normalizados.
- `src/cli/main.c`: `tau models list`; la ayuda describe el comando.
- Tests: `test_ai_types`, `test_model`, `test_auth`, `test_faux`,
  `test_anthropic`, `test_openai`, `cli_models_list`, `cli_models_unknown`.

Pendiente de M2 al cerrar este resumen: vtable/registro de proveedores, storage
de auth `0600` y `--print` real. Esos tres puntos se completaron después; ver
`RESUMEN-2.md`.

## 7. Tests

30 tests CTest al cierre de este resumen:

- M0: `test_err`, `test_str`, `test_buf`, `test_vec`, `test_map`, `test_arena`,
  `test_json`, `test_utf8`, `test_path`, `test_fs`, `test_proc`, `test_log`.
- M1: `test_sched`, `test_stream`, `test_sse`, `test_http`, `test_base64`,
  `test_sha256`, `test_uuid`.
- M2: `test_ai_types`, `test_model`, `test_auth`, `test_faux`,
  `test_anthropic`, `test_openai`.
- CLI: `cli_version`, `cli_help`, `cli_unknown`, `cli_models_list`,
  `cli_models_unknown`.

El estado actual agrega `test_provider`, `cli_print_faux` y `cli_print_usage`;
total 33 tests. Ver `RESUMEN-2.md`.

Cobertura M1 destacada:

- Reactor: orden y cancelación de timers, fd legible, posts encadenados, stop y
  ausencia de trabajo.
- SSE: split byte a byte, CRLF, comentarios, retry, EOF y límites.
- HTTP: GET, POST con body, headers, chunked, 500, timeout, conexión rechazada,
  cancelación por timer y cancelación a mitad de body.
- Base64/SHA-256/UUID: vectores conocidos, roundtrips, entradas inválidas y
  bits de versión/variante.

## 8. Verificación

Comandos ejecutados:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j4
ctest --test-dir build --output-on-failure

cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j4
ctest --test-dir build-release --output-on-failure

cmake -S . -B build-clang -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=clang
cmake --build build-clang -j4
ctest --test-dir build-clang --output-on-failure

cmake -S . -B build-san -DCMAKE_BUILD_TYPE=Debug -DTAU_SANITIZE=ON -DCMAKE_C_COMPILER=clang
cmake --build build-san -j4
ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1 \
ctest --test-dir build-san --output-on-failure
```

Resultados:

- Debug GCC: 30/30.
- Release GCC: 30/30.
- Debug Clang: 30/30.
- ASan/UBSan/LSan: 30/30.
- Tests solo usan `127.0.0.1`; no hay red externa.

## 9. Incidentes corregidos

- `yyjson_read_opts` recibe `char *` no const. Se resolvió con un helper de
  unión (`json_readable_input`) para evitar `-Wcast-qual`; nunca se usa
  `YYJSON_READ_INSITU`.
- `tau_json_parse` libera el documento previo. Eso expuso que `tau_json`
  debía inicializarse; se agregó `tau_json_init`.
- `tau_str_appendf` valida overflow de `len + needed`.
- SSE: parámetro `err` sin uso en `sse_dispatch` corregido para `-Werror`.
- HTTP test: buffer de mensaje de error ampliado a 512 bytes.
- Stream test: ownership de un evento que no entró al stream corregido.

## 10. Estado del repositorio

- `M0`: commit `7f7341e` (`feat: bootstrap tau C99 core, tests, and CI`).
- `M1`: commit `5fae054` (`feat: add tau I/O runtime, HTTP, SSE, and crypto helpers`).
- `M2` (base pi-ai): commit `b19dbf2`
  (`feat: add AI types, model catalog, auth, and faux provider`).
- Anthropic: commit `83cab9a`
  (`feat: add streaming Anthropic Messages adapter`).
- OpenAI: commit `e32a159`
  (`feat: add streaming OpenAI Completions adapter`).
- Los directorios `build/`, `build-release/`, `build-clang/`, `build-san/`
  están ignorados por `.gitignore`.

## 11. Pendiente

- **M2**: vtable, auth `0600` y `tau --print` ya completados; ver
  `RESUMEN-2.md`. Quedan `--mode json`, retries/backoff y fixtures de wire.
- Luego M3-M5 según `docs/PORT-PLAN.md` y `PLAN-1.md`.

Para retomar: leer `PLAN-1.md` (acciones) y `AGENTS.md` (reglas). El plan de
largo plazo está en `docs/PORT-PLAN.md`.
