# PLAN-1 - Plan de acción inmediato

Fecha: 2026-10-23
Estado: M2 en progreso. M1 completado; la base de pi-ai (tipos, catálogo,
auth y faux) y los adaptadores Anthropic y OpenAI ya están implementados. Este
documento es el plan operativo para retomar el trabajo después de una
compactación de contexto.

Documentos relacionados:

- `AGENTS.md`: reglas del repositorio.
- `docs/PORT-PLAN.md`: plan completo del port (M0-M9).
- `RESUMEN-1.md`: resumen de M0-M2, actualizado con OpenAI.
- `RESUMEN-2.md`: resumen del adaptador OpenAI y cierre de la verificación de
  M2.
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

## 2. Estado actual (M1 + M2 parcial)

### Implementado y verificado

- CMake con C99 estricto (`-Wall -Wextra -Wpedantic -Werror`).
- `src/core/`: `err`, `str`, `buf`, `vec`, `map`, `arena`, `log`, `json`,
  `utf8`, `sched`, `stream`, `http`, `sse`, `base64`, `sha256`, `uuid`.
- `src/platform/posix/`: time, fs, path, proc, random.
- `src/ai/`: `types`, `model` (parser `provider/id[:thinking]` + catálogo),
  `auth` (clave explícita, `~/.pi/agent/auth.json` y env), `faux` (proveedor
  determinista), `provider` (vtable/registro por API), `anthropic` (streaming
  HTTP/SSE con texto, thinking, tool calls y errores HTTP) y `openai`
  (streaming Chat Completions con texto, reasoning, tool calls, imágenes,
  usage y errores HTTP).
- Reactor `poll` con timers, fd watchers, posts, cancelación y stop.
- `libcurl` multi integrado al reactor; GET/POST, headers, body, proxy,
  timeouts, redirects, streaming y cancelación.
- Parser SSE incremental con límites y flush en EOF.
- Servidor HTTP local de test con respuestas chunked.
- `src/cli/main.c`: `--version`, `--help`, `models list` y `--print`.
- `third_party/`: `yyjson 0.10.0`, `utf8proc 2.9.0`.
- 33 tests CTest (26 unitarios + 7 CLI), verdes en Debug/Release GCC,
  Debug Clang y ASan/UBSan+LSan.
- CI Linux gcc/clang, macOS clang y sanitizers; `libcurl` instalado en CI.

### No implementado

- `--mode json` (espera el flujo de eventos de sesión/agente).
- Retries/backoff y fixtures de wire adicionales.
- Agente, sesiones, tools, RPC.
- TUI.

## 3. Siguiente objetivo: M2 - pi-ai fase 1

Objetivo: hablar con Anthropic y OpenAI, streamear eventos normalizados y
exponer un `tau --print` mínimo contra un proveedor real o un `faux` local.

### 3.1 Módulos propuestos

```
src/ai/types.[ch]          # mensajes, contenido, usage, stop reason, eventos
src/ai/model.[ch]          # identificación provider/id, capabilities, costos
src/ai/catalog.[ch]        # catálogo embebido + parser de catálogo remoto
src/ai/auth.[ch]           # resolución de API keys; storage 0600
src/ai/provider.[ch]       # vtable de proveedor y registro
src/ai/http_client.[ch]    # wrapper de tau_http para requests JSON/SSE
src/ai/anthropic.[ch]      # adaptador anthropic-messages
src/ai/openai.[ch]         # adaptador openai-completions
src/ai/faux.[ch]           # proveedor determinista para tests
src/cli/cmd_models.c       # tau models list
src/cli/cmd_print.c        # tau --print
test/test_ai_types.c
test/test_catalog.c
test/test_anthropic.c
test/test_openai.c
test/test_auth.c
test/test_faux.c
test/fixtures/ai/*.sse
```

Los nombres pueden ajustarse, pero mantener: tipos normalizados, vtable de
proveedor, HTTP/SSE sobre `tau_sched`, y tests con servidor local.

### 3.2 Tipos mínimos

- `tau_ai_role` (`system`, `user`, `assistant`, `tool`).
- `tau_ai_content` como unión etiquetada: texto, imagen, tool call,
  tool result, thinking.
- `tau_ai_message` con `role`, `content[]`, `usage`.
- `tau_ai_usage`: input/output/cache read/cache write, costo opcional.
- `tau_ai_stop_reason`: end, length, tool call, error, aborted.
- Eventos de stream: `start`, `text_delta`, `thinking_delta`,
  `toolcall_delta`, `toolcall_end`, `usage`, `done`, `error`.
- `tau_ai_request`: modelo, mensajes, tools, temperatura, max tokens,
  `thinking`, headers extra, timeout.

Regla: los eventos normalizados deben conservar el orden observable de `pi`
para el mismo fixture. El adaptador traduce el wire del proveedor; el agente no
ve JSON del proveedor.

### 3.3 Catálogo y auth

- Catálogo embebido con un subconjunto inicial: Anthropic y OpenAI.
- `provider/id` y sufijo `:thinking` como en `pi`; parseo estricto.
- Resolución de API key: flag explícito, variable de entorno, archivo de auth.
- Archivos de credenciales con permisos `0600`; nunca loguear secretos.
- `tau models list` imprime provider, id, contexto y capabilities.

### 3.4 Adaptadores

**Anthropic Messages**

- `POST /v1/messages`, headers `x-api-key`, `anthropic-version`.
- SSE con `message_start`, `content_block_start/delta/stop`,
  `message_delta`, `message_stop`, `ping`, `error`.
- Mapear `tool_use`/`tool_result`, `thinking`, cache control y usage.

**OpenAI Completions**

- `POST /v1/chat/completions` con `stream: true`.
- SSE `data: {...}` y `data: [DONE]`.
- Mapear `choices[].delta` (content, reasoning, tool_calls), `finish_reason`,
  usage y errores.

**Faux**

- Sin red. Genera una secuencia fija de eventos para tests del agente (M3).
- Permite probar cancelación, backpressure y errores sin proveedor real.

### 3.5 Integración HTTP/SSE

- `tau_ai_http_request` usa `tau_http_start` con callbacks de headers/body.
- Un `tau_sse` por stream; el body callback alimenta el parser.
- El parser traduce eventos del proveedor a `tau_ai_event` y los entrega al
  consumidor.
- Cancelación: abortar `tau_http`, cerrar SSE y emitir `error/aborted` una sola
  vez.
- Errores HTTP no-2xx: leer body de error, mapear a `tau_err` con status y
  mensaje del proveedor.
- Retry/backoff: solo para 429/5xx y errores de red; máximo configurable.
  Respetar `retry-after` si está presente.

### 3.6 CLI mínima

```
tau models list [--json]
tau --print "prompt" --model provider/id [--system "..."] [--max-tokens N]
```

`--print`:

1. Resuelve modelo y auth.
2. Construye un request con system + user.
3. Crea `tau_sched` y `tau_http_client`.
4. Consume el stream y escribe texto a stdout.
5. Al terminar, imprime usage a stderr solo con `--verbose`.
6. Exit code 0 en éxito, 1 en error de proveedor, 2 en uso inválido.

### 3.7 Tests mínimos

- Parseo de `provider/id[:thinking]` válido/inválido.
- Catálogo: lookup, capabilities, modelo desconocido.
- Auth: precedencia flag/env/archivo; permisos; secreto no logueado.
- Anthropic: fixture SSE completo, split byte a byte, tool call, thinking,
  error HTTP, timeout y cancelación.
- OpenAI: fixture SSE completo, `[DONE]`, tool calls, usage, error HTTP.
- Faux: secuencia determinista y cancelación.
- `--print` contra servidor local que simula Anthropic/OpenAI.
- Sin red externa. Todo en `127.0.0.1` con puerto efímero.

### 3.8 Criterios de aceptación

- Para cada fixture, la secuencia de eventos normalizados coincide con `pi`
  (tipo, orden y contenido).
- Un `--print` contra el servidor local produce el texto esperado y exit 0.
- Timeout, 429/5xx y cancelación no filtran memoria (LSan).
- Builds Debug/Release GCC, Debug Clang y ASan/UBSan en verde.
- `tau models list` funciona sin red.

## 4. Hoja de ruta posterior

### M3 - Agent core

- `agent_loop`, `agent_loop_continue`, `Agent`.
- Steering, follow-up, queue modes, tool modes, abort.
- `beforeToolCall`/`afterToolCall`/`finishTurn`/`prepareNextTurn`.
- Eventos `agent_*`, `turn_*`, `message_*`.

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

1. **C99 + POSIX.1-2008**, no C11. Sin `stdatomic.h` ni `threads.h`.
2. **Un solo hilo/reactor** para I/O. `pthread` solo en fixtures de test.
3. **libcurl** es la única dependencia dinámica obligatoria.
4. **yyjson** se usa para lectura/escritura hasta M4.
5. **`tau_json` requiere `tau_json_init`** (o `= {0}`) antes del primer uso.
6. **Linux primero**, macOS se mantiene compilando. Windows en M9.
7. **Sin TUI** en el alcance inicial.
8. **Sin red externa en tests**.
9. **Handles HTTP caller-owned**: liberar antes de `tau_http_free`.
10. **SSE**: un evento solo se despacha si hubo `data:`; EOF flushea pendiente.
11. **UUID v4** usa `/dev/urandom`; no hay fallback débil.

## 6. Notas de implementación

- Los tests se descubren por el glob `test/test_*.c`; un archivo nuevo se
  registra solo.
- Los targets de terceros no heredan los warnings estrictos.
- `tau_test` ejecuta CTest: `cmake --build build --target tau_test`.
- Para ASan: `-DTAU_SANITIZE=ON` y `ASAN_OPTIONS=detect_leaks=1`.
- `tau_http_cancel` puede llamarse desde callbacks de libcurl: marca el
  handle y el reactor lo remueve al volver del callback.
- `tau_sched_run` devuelve `TAU_ERR_STATE` si no queda trabajo pendiente.

## 7. Checklist de reanudación

1. Leer `AGENTS.md`, este archivo, `RESUMEN-1.md`, `RESUMEN-2.md`,
   `RESUMEN-3.md` y `docs/PORT-PLAN.md`.
2. `git status` para confirmar que no hay trabajo ajeno.
3. [x] Definir `ai/types.h` y tests de estructuras/eventos.
4. [x] Implementar catálogo y parser `provider/id`.
5. [x] Implementar auth por clave explícita/env y tests de precedencia.
6. [x] Implementar `faux` + tests.
7. [x] Implementar `tau models list` y test CLI.
8. [x] Implementar vtable de proveedor y registro.
9. [x] Implementar Anthropic sobre HTTP/SSE con fixtures.
10. [x] Implementar OpenAI sobre HTTP/SSE con fixtures.
11. [x] Implementar storage de auth `0600`.
12. [x] Implementar `--print`; `--mode json` queda pendiente.
13. [x] Correr las cuatro configuraciones de build.
14. [ ] Actualizar `docs/PORT-PLAN.md` (M2 completado) y `README.md` al cerrar M2.
