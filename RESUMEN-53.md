# RESUMEN-53 - Auditoría del alcance OpenAI/Anthropic

Fecha: 2026-11-04
Estado: correcciones implementadas, verificadas en local y publicadas en
`2e39987`. CI pendiente de confirmar.

## Objetivo

Auditar la superficie que realmente se va a usar (APIs compatibles con OpenAI
y Anthropic) para detectar huecos, errores y falta de tests; corregir lo que
está roto y regenerar la lista de pendientes.

## Hallazgos corregidos

### 1. Anthropic descartaba los bloques de thinking al reenviar historial

`build_content_block()` devolvía `NULL` para `TAU_AI_CONTENT_THINKING` y el
bucle de mensajes los salteaba. Con thinking extendido y tool use, Anthropic
exige devolver los bloques `thinking`/`redacted_thinking` sin modificar; sin
esto el turno siguiente podía fallar o perder el razonamiento.

- Se agregó `build_thinking_block()`: reenvía `{type:"thinking", thinking,
  signature}` cuando hay firma; `redacted_thinking` se guarda como payload JSON
  opaco en `signature` y se reenvía tal cual.
- Thinking sin firma se degrada a un bloque `text` (misma política que pi), en
  vez de perderse.
- `content_block_start` de tipo `thinking` ahora conserva la firma si ya viene
  en el bloque.

### 2. `signature_delta` reemplazaba en vez de concatenar

Cada `signature_delta` liberaba la firma anterior. Anthropic puede partir la
firma en varios deltas; ahora se concatena (test con `"sig-"` + `"1"`).

### 3. `openai-responses` no backfilleaba más de un item de razonamiento

El bucle de `response.completed` cortaba tras el primer bloque de thinking
aunque el `id` no coincidiera. Ahora recorre todos los bloques y solo corta
cuando encuentra el `id` correspondiente (test con `rs_a` y `rs_b`).

### 4. `openai-responses` borraba los deltas de thinking si el item final no
traía summary

`output_item.done` llamado con `summary`/`content` vacíos reemplazaba el texto
por `""`. Ahora conserva lo ya streameado y solo reemplaza cuando el item trae
contenido (test con delta `kept` y done sin summary).

### 5. `max_output_tokens` sin mínimo

OpenAI Responses exige >= 16. Se aplica el mismo clamp que pi (`max(1, 16)`).

### 6. Tool calls huérfanas al abortar un batch

Al abortar durante la preparación/ejecución de tools, los calls restantes no
recibían `tool_result`. OpenAI y Anthropic rechazan un `tool_use` sin su
`tool_result` en el turno siguiente.

- Secuencial: se eliminó el `break`; los calls restantes reciben
  `"Operation aborted"` con `is_error`.
- Paralelo: se procesan todos los calls (sin ejecutar los restantes) para que
  todos tengan resultado.
- Tests nuevos con `SCRIPT_TWO_TOOLS` y `SCRIPT_PARALLEL_TOOLS`.

### 7. Turnos abortados/con error se reenviaban al proveedor

El agente guarda el mensaje assistant abortado en el historial (correcto para
la sesión/HTML), pero los requests lo reenviaban con tool calls parciales o
reasoning incompleto. Ahora `openai-completions`, `anthropic-messages` y
`openai-responses` omiten los mensajes assistant con `stop_reason` `error` o
`aborted`, igual que `transformMessages` de pi. Tests de request en los tres
adaptadores.

### 8. Cobertura y documentación

- `test_session` ahora fija que `thinkingSignature` y el id compuesto
  `call1|fc_1` sobreviven a guardar/cargar.
- Se corrigieron conteos de tests y se agregó esta rebanada a los documentos.

## Hallazgos sin cambios (pendientes ya listados)

- Endpoints compatibles arbitrarios (settings + CLI), Azure, `cache_control`/
  headers beta/`stop_sequences` para proxies Anthropic y modelos declarados por
  el usuario siguen en `TODO.md`.
- No hay un test end-to-end que ejecute un tool call real de Responses a través
  del agente y la sesión; la ruta se verificó por inspección (`call.id =
  content->tool_call_id`, `set_tool_result(..., call->id)`) y por los tests de
  aborto/persistencia. Queda como mejora de cobertura, no como bug conocido.
- La confirmación de CI de las rebanadas publicadas sigue pendiente (la API de
  GitHub no expone los runs sin autenticación).

## Publicación

Commit: `2e39987 fix(ai): replay Anthropic thinking and keep tool calls paired
on abort`, pusheado a `main`. Falta la confirmación de los seis jobs de CI.

## Tests

- `test_openai_responses`: 192 checks (replay, backfill múltiple, deltas,
  clamp, turno abortado omitido).
- `test_anthropic`: 171 checks (thinking firmado, redacted, firma partida,
  thinking sin firma, turno abortado omitido).
- `test_openai`: 156 checks (turno abortado omitido).
- `test_agent`: 448 checks (pareo de tools al abortar, secuencial y paralelo).
- `test_session`: 583 checks (firma y id compuesto persistentes).
- `test_model`: 99 checks.

## Verificación

- Debug GCC: 87/87 tests.
- Release GCC: 87/87.
- Clang ASan/UBSan+LSan (`ASAN_OPTIONS=detect_leaks=1`): 87/87.
- `TAU_WITH_LUA=OFF`: 84/84.
- `git diff --check` limpio; sin warnings nuevos (`-Wall -Wextra -Werror`).

## Archivos principales

- `src/ai/anthropic.c`: replay de thinking/redacted y firma concatenada.
- `src/ai/openai_responses.c`: backfill múltiple, deltas, clamp, skip de turnos
  abortados.
- `src/ai/openai.c`: skip de turnos abortados.
- `src/agent/loop.c`: pareo de tool results al abortar (secuencial y paralelo).
- `test/test_anthropic.c`, `test/test_openai_responses.c`, `test/test_openai.c`,
  `test/test_agent.c`, `test/test_session.c`.
- `TODO.md`, `PLAN-1.md`, `docs/PORT-PLAN.md`, `README.md`.
