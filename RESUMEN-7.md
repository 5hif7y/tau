# RESUMEN-7 - Cierre de M3 y límite de concurrencia

Fecha: 2026-10-23
Repositorio: `/home/shifty/AI-DEV/pi-port/tau`
Referencia de origen: `/home/shifty/AI-DEV/pi-port/pi` (commit `42cb822f1`)
Base: `170b859`; HEAD al crear este resumen: `cb13583`

## 1. Alcance

Este bloque cierra M3 (agent core) y documenta la única divergencia consciente:
los callbacks de tools son síncronos, por lo que no hay solapamiento real de
ejecución aunque el scheduling paralelo y el orden de eventos sigan a `pi`.

Cambios incluidos:

- Override secuencial por tool.
- Normalización de argumentos antes de la validación (`prepare_arguments`).
- Reemplazo de argumentos desde `beforeToolCall` sin revalidación.
- Tests de stop `length`, terminación total/mixta de tools, orden de
  `finishTurn`, steering encolado durante `prepareNextTurn` y continuación
  context-only.

## 2. Commits

- `ef45029 feat: honor per-tool sequential execution mode`
- `c62b790 feat: normalize tool arguments before validation`
- `ec48759 test: cover length truncation and tool termination`
- `d3093be test: cover finish_turn ordering and next-turn steering`
- `39c5012 feat: allow beforeToolCall to replace tool arguments`
- `cb13583 test: cover context-only continuation`

## 3. Modo secuencial por tool

Se separó el modo del batch del override por tool:

```c
typedef enum {
	TAU_AGENT_TOOL_SEQUENTIAL,
	TAU_AGENT_TOOL_PARALLEL
} tau_agent_tool_mode;

typedef enum {
	TAU_AGENT_TOOL_EXEC_INHERIT,
	TAU_AGENT_TOOL_EXEC_SEQUENTIAL,
	TAU_AGENT_TOOL_EXEC_PARALLEL
} tau_agent_tool_execution_mode;
```

Si el agente está en modo paralelo pero alguna tool del batch tiene
`TAU_AGENT_TOOL_EXEC_SEQUENTIAL`, el batch completo se ejecuta secuencialmente.
Esto replica `executionMode: "sequential"` de `pi`. El default
`TAU_AGENT_TOOL_EXEC_INHERIT` hereda el modo del agente.

El test de regresión usa `tool_mode=TAU_AGENT_TOOL_PARALLEL` con una tool
secuencial y verifica el orden de eventos `SESESE` en lugar del orden paralelo.

## 4. Normalización de argumentos

`tau_agent_tool` incorpora:

```c
typedef int (*tau_agent_prepare_arguments_fn)(const char *arguments_json,
											  tau_str *out, void *userdata,
											  tau_err *err);
```

`prepare_arguments` se ejecuta antes de la validación del schema y antes de
`beforeToolCall`, en ambos modos de batch. El callback escribe el JSON
normalizado en un `tau_str` propiedad del agente; un buffer vacío significa
usar los argumentos originales. El buffer se libera al terminar el call.

Esto replica `prepareArguments` de `pi` y permite que las coding tools acepten
formatos legacy sin duplicar la normalización en `execute`.

## 5. beforeToolCall mutable

El hook ahora recibe `tau_agent_tool_call *` en lugar de una vista const. Puede
reemplazar `call->arguments_json` para cambiar lo que recibe `execute`. El
reemplazo no se revalida, igual que `pi`; el puntero debe seguir vivo hasta que
`execute` retorne.

El test dedicado entrega argumentos válidos al schema original, los cambia a un
tipo distinto desde el hook y verifica que `execute` recibe el valor mutado.

## 6. Cobertura agregada

- Stop `length`: no se ejecuta ninguna tool truncada, se generan results de
  error y el loop continúa para que el modelo reintente.
- `terminate`: batch completo terminado y batch mixto que continúa.
- `finishTurn`: se ejecuta después de persistir los tool results y antes de
  `turn_end`; recibe el assistant y los results finales.
- `prepareNextTurn`: el steering encolado desde el hook se drena antes del
  siguiente request.
- Continuación context-only: `finishTurn` con `continue` y sin tools ni colas
  produce exactamente un request adicional sin mensaje de usuario nuevo.
- `beforeToolCall`: reemplazo de argumentos sin revalidación.

## 7. Divergencia de concurrencia

`TAU_AGENT_TOOL_PARALLEL` conserva el scheduling observable de `pi`:

1. Todos los tool calls emiten `tool_execution_start`.
2. Las tools desconocidas o inválidas terminan durante la preparación.
3. Los results preparados terminan antes de agregarse al transcript.
4. Los mensajes se persisten en el orden de los calls.

La diferencia es el tiempo de ejecución: la API C usa callbacks síncronos, así
que los cuerpos de las tools se ejecutan uno por uno. No hay overlap de CPU,
I/O ni espera, y `tool_execution_end` no puede reflejar un orden de completado
distinto del orden de calls. No se usan hilos ni `stdatomic.h`.

Esta divergencia se acepta para M3 porque el contrato público observable
(eventos, transcript y orden de results) coincide con `pi` en los escenarios
soportados. Si M4 necesita concurrencia real, la vía es una API asíncrona de
tools con callbacks de completion, no hilos implícitos.

## 8. Verificación

Las cuatro configuraciones pasan:

- Debug GCC: **37/37** CTest; `test_agent` **373 checks**.
- Release GCC: **37/37** CTest; `test_agent` **373 checks**.
- Debug Clang: **37/37** CTest; `test_agent` **373 checks**.
- ASan/UBSan+LSan: **37/37** CTest; `test_agent` **373 checks**.

`test_coding_tools` ejecuta **217 checks** y `test_ai_types` **128 checks**. Todos
los tests usan solo `127.0.0.1` y no acceden a red externa.

## 9. Estado de M3 y siguiente paso

M3 queda cerrado con la divergencia de concurrencia documentada. Los escenarios
relevantes de `packages/agent/test/agent-loop.test.ts` que no dependen de una
API asíncrona están cubiertos; los que dependen de overlap real no son
representables con la API C actual.

Siguiente hito: **M4 (coding core)**, ya iniciado con las siete tools
integradas (`read`, `write`, `edit`, `ls`, `find`, `grep` y `bash`).

- `--mode json` y eventos de sesión.
- Sesiones JSONL v3, ramas, fork/clone y migración.
- System prompt, `AGENTS.md`/`CLAUDE.md`, skills, settings y trust.
- Tools `read` (hecho), `write` (hecho), `edit` (hecho), `ls` (hecho),
  `find` (hecho), `grep` (hecho), `bash` (hecho).
- Compactación, usage/costos y modos `text`/`print`/`json`.

## 10. Archivos

Modificados:

- `src/agent/types.h`: modo de ejecución por tool, `prepare_arguments` y hook
  `beforeToolCall` mutable.
- `src/agent/loop.c`: batch secuencial forzado, normalización de argumentos y
  ejecución de argumentos mutados.
- `test/test_agent.c`: tests de modo secuencial, normalización, mutación,
  `length`, `terminate`, orden de `finishTurn`, steering en `prepareNextTurn` y
  continuación context-only.
- `README.md`, `PLAN-1.md`, `docs/PORT-PLAN.md`, `RESUMEN-6.md`.

Nuevo:

- `RESUMEN-7.md`.
- `src/coding/tools.[ch]` y `test/test_coding_tools.c` (primer avance de M4:
  `read`, `write`, `edit`, `ls`, `find`, `grep` y `bash`).
