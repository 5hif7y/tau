# RESUMEN-4 - Retries, fixtures y cierre de M2

Fecha: 2026-10-23
Repositorio: `/home/shifty/AI-DEV/pi-port/tau`
Referencia de origen: `/home/shifty/AI-DEV/pi-port/pi` (commit `42cb822f1`)
Base: `dfa2799` (`docs: add RESUMEN-3 for M2 continuation`)

## 1. Alcance

Este bloque cierra los dos pendientes funcionales de M2:

- Retries/backoff equivalentes a `provider-retry.ts`.
- Fixtures de wire adicionales con comparación de secuencias.

`--mode json` no se implementa aquí. Depende del header de sesión y de los
eventos del agente, por lo que se traslada a M4. M2 queda cerrado.

## 2. Política de retries

Archivos nuevos:

- `src/ai/retry.h`
- `src/ai/retry.c`
- `test/test_retry.c`

API:

- `tau_ai_retry_headers` captura `retry-after-ms`, `retry-after` y
  `x-should-retry` desde el callback de headers de `tau_http`.
- `tau_ai_retry_status()` marca 408, 409, 429 y cualquier `>= 500`.
- `tau_ai_retry_allowed()` aplica `x-should-retry: true/false` como override.
- `tau_ai_retry_delay_ms()` prioriza `retry-after-ms`, luego `retry-after` en
  segundos, y si no hay headers usa backoff exponencial 500ms, 1000ms, 2000ms,
  ... con tope de 8s.
- `max_retry_delay_ms == 0` usa el cap por defecto de 60s.
  `TAU_AI_RETRY_NO_DELAY_CAP` desactiva el cap.
- Un delay pedido por el servidor mayor al cap es terminal y devuelve
  `TAU_ERR_PROVIDER` con `Server requested Ns retry delay (max: Ms)`.
- `tau_ai_retry_is_retryable_message()` clasifica errores de assistant sin
  regexes: patrones no reintentables (quota/billing/límites de suscripción) y
  reintentables (overloaded, rate limit, 429/5xx, red, EOF prematuro, etc.).
- `tau_ai_retry_agent_delay_ms()` expone el backoff para el loop del agente.

Configuración:

- `tau_ai_request`, `tau_ai_anthropic_options` y `tau_ai_openai_options`
  agregan `max_retries` y `max_retry_delay_ms`.
- `tau_ai_provider_stream()` reenvía ambos campos.
- El default es `max_retries = 0`, por lo que el comportamiento previo no
  cambia.

Integración en adaptadores:

- Cada intento construye su propio `tau_sched`, `tau_http`, `tau_sse` y
  `tau_ai_message`.
- Un intento fallido no emite eventos. El loop de retry decide si descarta el
  mensaje o emite un único `ERROR`.
- Solo se reintenta antes del primer evento (`result.started == false`). Un
  fallo de red o timeout también es reintentable.
- Un fallo de transporte después de eventos parciales se reporta una vez y no
  se reintenta, evitando duplicar deltas.
- Si el delay excede el cap, se emite el error original una vez y el `tau_err`
  devuelto incluye el mensaje del cap.

## 3. Servidor de test

`test/support/test_server.[ch]` agrega:

- `tau_test_response.headers`: líneas de header crudas terminadas en CRLF.
- `tau_test_server_start_sequence()`: sirve respuestas en orden de request y
  reutiliza la última al agotar la secuencia.
- Razones HTTP para 408, 409, 429, 502, 503, 504, 520 y 524.

El array de respuestas se copia; los bodies y headers siguen siendo del caller
y deben vivir hasta `tau_test_server_stop()`.

Tests de retry:

- `test_retry`: headers, estados, overrides, delays, cap, clasificación y
  backoff de agente.
- `test_anthropic`: éxito tras 503, `x-should-retry: false`, retries agotados
  y delay cap.
- `test_openai`: los mismos cuatro escenarios.

## 4. Fixtures de wire

Archivos nuevos:

- `test/fixtures/ai/anthropic_text.sse`
- `test/fixtures/ai/openai_text.sse`
- `test/support/test_fixture.[ch]`
- `test/test_wire_fixtures.c`

Cobertura:

- CRLF en todas las líneas.
- Comentarios SSE y `ping`.
- Anthropic: `message_start`, texto en dos deltas, usage con cache read/write
  y `message_stop`.
- OpenAI: chunk inicial de rol, dos deltas, chunk solo-usage con `choices: []`
  y `[DONE]` sin línea en blanco final.
- El servidor entrega los fixtures en chunks de 7 y 5 bytes para forzar
  divisiones arbitrarias.
- Se verifica texto, stop reason, usage y secuencia exacta de eventos.

Procedencia: los fixtures se derivan de
`packages/ai/test/anthropic-sse-parsing.test.ts` y
`packages/ai/test/openai-completions-provider-stream-event.test.ts` en
`42cb822f1`, renderizados como SSE crudo para tau. No son byte-idénticos.

## 5. Verificación

Comandos ejecutados hasta ahora:

```sh
cmake --build build -j4
ctest --test-dir build --output-on-failure

cmake --build build-san -j4
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-san --output-on-failure
```

Resultado al cierre de M2: **35/35** en Debug GCC y ASan/UBSan+LSan. Release
GCC y Debug Clang también quedaron verdes. Los tests usan solo `127.0.0.1`.

Nota posterior (M3): `test/test_agent.c` agrega un test y 171 checks; la suite
actual es **36/36** en las cuatro configuraciones. Ver `RESUMEN-5.md`.

## 6. Estado y siguiente paso

- M2 cerrado.
- `--mode json` movido a M4.
- Siguiente: M3, empezando por `src/agent/types.[ch]`, `loop.[ch]` y `agent.[ch]`.
- Prioridad de M3: orden exacto de eventos, tool calls secuenciales, steering,
  follow-up, queue modes y abort.
