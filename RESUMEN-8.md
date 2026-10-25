# RESUMEN-8 - M4: sesiones JSONL v3 y `--mode json`

Fecha: 2026-10-25
Estado: M4 en progreso. Las siete coding tools estaban cerradas en `RESUMEN-7.md`.
Esta entrega agrega el núcleo de sesiones compatibles con JSONL v3, la
serialización de mensajes/eventos y el modo JSON no interactivo.

## Implementado

### Sesiones (`src/coding/session.[ch]`)

- Header `type:"session"`, `version:3`, `id`, `timestamp`, `cwd` y
  `parentSession` opcional.
- Entradas append-only con `id` (8 hex), `parentId`, `timestamp` y `type`.
- `tau_session` mantiene el leaf actual; cada entrada nueva se enlaza al leaf
  anterior, formando el árbol de `pi`.
- Entradas implementadas:
  - `message` con round-trip de system/user/assistant/toolResult, texto,
    thinking + signature, imágenes base64, tool calls, usage/costos,
    `stopReason`, `responseId` y `errorMessage`.
  - `model_change`
  - `thinking_level_change`
  - `usage`
- Persistencia perezosa: el archivo se crea en el primer `message` o en
  `tau_session_flush`/`tau_session_write`; las entradas de setup quedan en
  memoria hasta entonces.
- Carga de archivos v3: se ignoran líneas JSON inválidas, se rechazan headers
  ausentes y versiones distintas de 3.
- `tau_session_message_to_json` y `tau_session_header_json` reutilizables por
  otros modos.
- APIs de archivo nuevas en la capa POSIX: escritura exclusiva (`O_EXCL`) y
  append (`O_APPEND`).

### Eventos JSON (`src/coding/events.[ch]`)

- Serialización de `agent_start`, `agent_end`, `turn_start`, `turn_end`,
  `message_start`, `message_update`, `message_end`,
  `tool_execution_start/update/end`.
- Los mensajes usan el mismo formato que las sesiones.
- `message_update` incluye `usage` y `assistantMessageEvent` (tipo,
  `contentIndex`, delta/texto, tool call id/nombre, reason o error).
- Los tool results incluyen `content`, `details` cuando existe, `isError`,
  `terminate` y `durationMs`.

### CLI `--mode json`

- `tau --mode json [prompt]` emite primero el header de sesión y luego un
  evento JSON por línea.
- `--session <path>` abre una sesión existente o crea una nueva; al reanudar,
  las entradas `message` se cargan en el transcript del agente antes del nuevo
  prompt.
- `--no-session` mantiene la sesión en memoria (sigue emitiendo el header).
- `--mode rpc` responde explícitamente que aún no está implementado.
- El modo JSON usa el agente completo y las siete coding tools, con
  `TAU_AGENT_TOOL_PARALLEL` y callbacks síncronos (misma divergencia de M3).

### Corrección de timestamps

- Se agregó `tau_wall_ms()` para timestamps de mensajes basados en
  `CLOCK_REALTIME`. Antes los mensajes usaban el reloj monotónico, lo que hacía
  que las sesiones no fueran compatibles con los timestamps Unix de `pi`.
- Las duraciones siguen usando el reloj monotónico.

## Tests

- `test_session`: 147 checks (header v3, orden/parent links, round-trip de
  mensajes y tool results con imagen, entradas de setup, archivo en memoria,
  JSON inválido, header ausente y versión no soportada).
- `test_events`: 36 checks (mensajes, `message_update`, tool start/end,
  `agent_end`).
- `test_agent`: 389 checks, incluye `tau_agent_append_messages`.
- `test_coding_tools`: 217 checks.
- `test_fs`: 37 checks; `test_proc`: 15 checks.
- Total: 44 tests CTest.
- Matriz ejecutada: Debug GCC, Release GCC, Debug Clang y ASan/UBSan+LSan.

## Divergencias y pendientes

- No se implementó todavía migración v1/v2, branches/fork/clone ni
  compactación. La carga solo acepta sesiones v3. (Actualización posterior:
  branching/fork quedaron implementados en `RESUMEN-9.md`.)
- El modo JSON no crea una sesión persistente por defecto; para persistir hay
  que pasar `--session`. El directorio automático de sesiones de `pi` queda
  pendiente.
- El formato de eventos es compatible en nombres y estructura general, pero
  algunos campos específicos de extensiones de `pi` no existen todavía.
- `--mode rpc`, settings, `AGENTS.md`/`CLAUDE.md`, skills y prompt templates
  siguen pendientes dentro de M4/M5.
