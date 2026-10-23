# PLAN-1 - Plan de acción inmediato

Fecha: 2026-10-23
Estado: M0 completado. Este documento es el plan operativo para retomar el
trabajo después de una compactación de contexto.

Documentos relacionados:

- `AGENTS.md`: reglas del repositorio.
- `docs/PORT-PLAN.md`: plan completo del port (M0-M9).
- `RESUMEN-1.md`: resumen de lo hecho hasta ahora.
- Fuente de referencia: `../pi` (TypeScript, commit `42cb822f1`).

## 1. Contexto

`tau` es un port de `pi` a **C99 + POSIX.1-2008**. El alcance inicial es
**non-interactive**:

- `--print` y `--mode json`.
- RPC JSONL (M5).
- API C embebida (M5).
- Sin TUI hasta nuevo aviso.

La compatibilidad objetivo es el comportamiento observable de `pi`: sesiones
JSONL v3, eventos de sesión, comandos RPC, CLI, configuración `.pi/` y wire de
proveedores.

## 2. Estado actual (M0)

### Implementado

- CMake con C99 estricto (`-Wall -Wextra -Wpedantic -Werror`).
- `src/core/`: `err`, `str`, `buf`, `vec`, `map`, `arena`, `log`, `json`,
  `utf8`.
- `src/platform/posix/`: time, fs, path, proc.
- `src/cli/main.c`: `--version` y `--help`.
- `third_party/`: `yyjson 0.10.0`, `utf8proc 2.9.0` (vendorizados y fijados).
- `test/`: 12 suites unitarias + 3 tests de CLI (15 tests CTest).
- `.github/workflows/ci.yml`: Linux gcc/clang Debug/Release, macOS clang,
  ASan/UBSan.
- `AGENTS.md`, `README.md`, `docs/PORT-PLAN.md`, `third_party/README.md`.

### Verificado

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Resultado: 15/15 en Debug GCC, Release GCC, Debug Clang y ASan/UBSan+LSan.

### No implementado

- Red, HTTP, SSE, reactor.
- Tipos de mensajes, modelos, proveedores, agente, sesiones, tools, RPC.
- `libcurl` todavía no es dependencia de build.

## 3. Siguiente objetivo: M1 - Runtime de I/O

### 3.1 Entregables

1. **Reactor** `src/core/sched.[ch]`
   - `poll()` + timers (min-heap) + fd watchers.
   - Callbacks tipados con `void *ctx`.
   - `tau_sched_post` para trabajo diferido.
   - `tau_sched_stop` para salida ordenada.
   - Sin busy-wait; timeout de `poll` calculado desde el próximo timer.

2. **Streams con backpressure** `src/core/stream.[ch]`
   - Cola FIFO acotada de eventos (`void *`).
   - `push` devuelve `TAU_ERR_AGAIN` si está llena; el productor HTTP pausa
     `libcurl` (`CURL_WRITEFUNC_PAUSE`) y reanuda al drenar.
   - `close`, `is_closed`, `set_consumer`, `drain`.
   - Sin bloqueo del reactor.

3. **HTTP** `src/core/http.[ch]`
   - `libcurl` modo multi (`CURLM`), integrado al reactor.
   - Request: método, URL, headers, body, timeouts, proxy, user-agent.
   - Callbacks: headers, body chunk, complete, error.
   - Cancelación limpia.
   - Soporte de `https` vía libcurl/OpenSSL del sistema.

4. **SSE incremental** `src/core/sse.[ch]`
   - Acepta chunks arbitrarios.
   - CRLF y LF; comentarios; `event:`, `data:` multilínea, `id:`, `retry:`.
   - Límites de línea/evento para evitar memoria ilimitada.
   - EOF sin línea final.

5. **Tests y CI**
   - Servidor HTTP local de test (sockets POSIX, puerto efímero, 127.0.0.1).
   - Fixtures SSE con división byte a byte.
   - `libcurl` en CMake (`find_package(CURL REQUIRED)`) y en CI.

### 3.2 APIs propuestas

```c
/* sched */
typedef void (*tau_fd_cb)(int fd, short revents, void *ctx);
typedef void (*tau_timer_cb)(void *ctx);
typedef void (*tau_post_cb)(void *ctx);

int  tau_sched_init(tau_sched *s, tau_err *err);
void tau_sched_free(tau_sched *s);
int  tau_sched_watch(tau_sched *s, int fd, short events, tau_fd_cb cb, void *ctx, tau_err *err);
int  tau_sched_unwatch(tau_sched *s, int fd);
int  tau_sched_timer(tau_sched *s, uint64_t deadline_ms, tau_timer_cb cb, void *ctx,
                     uint64_t *id, tau_err *err);
int  tau_sched_cancel_timer(tau_sched *s, uint64_t id);
int  tau_sched_post(tau_sched *s, tau_post_cb cb, void *ctx, tau_err *err);
int  tau_sched_run(tau_sched *s);
void tau_sched_stop(tau_sched *s);

/* stream */
typedef void (*tau_stream_sink)(void *event, void *ctx);
int  tau_stream_init(tau_stream *st, size_t capacity, tau_err *err);
void tau_stream_free(tau_stream *st);
int  tau_stream_push(tau_stream *st, void *event, tau_err *err); /* TAU_ERR_AGAIN si lleno */
int  tau_stream_pop(tau_stream *st, void **event);
int  tau_stream_close(tau_stream *st);
bool tau_stream_is_closed(const tau_stream *st);
void tau_stream_drain(tau_stream *st, tau_stream_sink sink, void *ctx);

/* http */
typedef struct {
    const char *method;
    const char *url;
    const char *const *headers; /* NULL-terminated "Name: value" */
    const void *body;
    size_t body_len;
    uint32_t connect_timeout_ms;
    uint32_t total_timeout_ms;
    bool follow_redirects;
} tau_http_request;

typedef struct {
    void (*on_headers)(const char *data, size_t len, void *ctx);
    void (*on_body)(const char *data, size_t len, void *ctx);
    void (*on_complete)(long status, tau_err *err, void *ctx);
} tau_http_callbacks;

int  tau_http_start(tau_sched *sched, const tau_http_request *req,
                    const tau_http_callbacks *cb, void *ctx,
                    tau_http **out, tau_err *err);
void tau_http_cancel(tau_http *http);
void tau_http_free(tau_http *http);

/* sse */
typedef struct {
    void (*on_event)(const char *event, const char *data, size_t data_len, void *ctx);
    void (*on_comment)(const char *text, size_t len, void *ctx);
    void (*on_retry)(uint64_t ms, void *ctx);
} tau_sse_callbacks;

int  tau_sse_init(tau_sse *p, const tau_sse_callbacks *cb, void *ctx, tau_err *err);
int  tau_sse_feed(tau_sse *p, const char *data, size_t len, tau_err *err);
int  tau_sse_end(tau_sse *p, tau_err *err);
void tau_sse_free(tau_sse *p);
```

Ajustar nombres/firmas si la implementación encuentra una forma más simple,
pero mantener: reactor único, callbacks, cancelación y backpressure.

### 3.3 Archivos a crear

```
src/core/sched.c
src/core/sched.h
src/core/stream.c
src/core/stream.h
src/core/http.c
src/core/http.h
src/core/sse.c
src/core/sse.h
test/test_sched.c
test/test_stream.c
test/test_http.c
test/test_sse.c
test/support/test_server.c
test/support/test_server.h
test/fixtures/sse/*.txt
```

Actualizar `CMakeLists.txt`, `test/CMakeLists.txt`, CI y documentación.

### 3.4 Tests mínimos

- Reactor: timer ordering, cancelación, fd legible, `post` diferido, stop.
- Stream: FIFO, límite, `AGAIN`, drenaje, cierre.
- SSE: `data:` simple, multilínea, comentarios, CRLF, split byte a byte,
  `event:`, `retry:`, EOF, límites.
- HTTP: GET, POST con body, headers, chunked, 500, timeout, cancelación a mitad
  de body, conexión rechazada.
- Sin red externa: solo `127.0.0.1` con puerto efímero.

### 3.5 Criterios de aceptación

- 100% de fixtures SSE parseados con cualquier división de chunks.
- Cancelar a mitad de HTTP no deja leaks (LSan).
- El reactor no ejecuta iteraciones en vacío (test con contador).
- Debug/Release GCC, Debug Clang y ASan/UBSan en verde.
- `libcurl` encontrado por CMake; CI instala `libcurl4-openssl-dev` en Ubuntu.

## 4. Hoja de ruta posterior

### M2 - pi-ai fase 1

- `ai/types`, `ai/model`, `ai/catalog`.
- Adaptadores `anthropic-messages` y `openai-completions`.
- Streaming, tools, thinking, cache, imágenes, retry.
- Auth por API key/env y storage `0600`.
- `tau models list`, resolución `provider/id:thinking`.
- `tau --print` real.

### M3 - Agent core

- `agent_loop`, `agent_loop_continue`, `Agent`.
- Steering, follow-up, queue modes, tool modes, abort.
- `beforeToolCall`/`afterToolCall`/`finishTurn`/`prepareNextTurn`.
- Proveedor `faux` para tests.

### M4 - Coding core

- Sesiones JSONL v3, árbol, ramas, fork/clone, migración.
- System prompt, AGENTS/CLAUDE, skills, prompt templates, settings, trust.
- Tools `read`, `write`, `edit`, `bash`, `ls`, `grep`, `find`.
- Compactación, usage/costos, modos `text`/`print`/`json`.

### M5 - RPC y API C

- 33 comandos RPC, eventos, `extension_ui_*`.
- Backpressure stdin/stdout.
- API C estable en `include/tau/`.
- Cliente de prueba de `pi` apuntando a `tau`.

## 5. Decisiones y supuestos

1. **C99 + POSIX.1-2008**, no C11. Sin `stdatomic.h` ni `threads.h`. La
   cancelación usa un flag de la capa `platform` (mutex/volatile).
2. **Un solo hilo/reactor** para I/O. Pool de pthreads solo para CPU pesado más
   adelante; no en M1.
3. **libcurl** es la única dependencia dinámica obligatoria.
4. **yyjson** se usa para escritura hasta M4; el writer byte-compatible de
   sesiones se implementa en M4.
5. **`tau_json` requiere `tau_json_init`** (o `= {0}`) antes del primer uso;
   `tau_json_parse` libera el documento previo.
6. **Linux primero**, macOS se mantiene compilando. Windows en M9.
7. **Sin TUI** en el alcance inicial.
8. **Sin red externa en tests**. Fixtures locales y servidor efímero.
9. **Extensiones TS** no se ejecutan in-process; decisión final en M8.
10. No commitear salvo pedido explícito del usuario.

## 6. Notas de implementación

- `yyjson_read_opts` recibe `char *` aunque no modifique el input. Se usa un
  helper con unión para evitar `-Wcast-qual`; nunca activar `YYJSON_READ_INSITU`.
- Los tests se descubren por el glob `test/test_*.c`; un archivo nuevo se
  registra solo.
- Los targets de terceros no heredan los warnings estrictos.
- `tau_test` ejecuta CTest: `cmake --build build --target tau_test`.
- Para ASan: `-DTAU_SANITIZE=ON` y `ASAN_OPTIONS=detect_leaks=1`.

## 7. Checklist de reanudación

1. Leer `AGENTS.md`, este archivo, `RESUMEN-1.md` y `docs/PORT-PLAN.md`.
2. `git status` para confirmar que no hay trabajo ajeno.
3. Implementar `sched` + tests.
4. Implementar `stream` + tests.
5. Implementar `sse` + tests (fixtures primero).
6. Implementar `http` + servidor local de test.
7. Integrar `libcurl` en CMake y CI.
8. Correr las cuatro configuraciones de build.
9. Actualizar `docs/PORT-PLAN.md` (M1 completado) y `README.md`.
