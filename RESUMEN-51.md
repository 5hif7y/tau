# RESUMEN-51 - Provider `openai-responses` (M7a)

Fecha: 2026-11-04
Estado: implementado, verificado en local y publicado en `d41a94a`. CI
pendiente de confirmar (el repositorio no expone los runs sin autenticación).

## Objetivo

Abrir M7 con la primera pieza de proveedores restantes: el API Responses de
OpenAI (`openai-responses`), que pi usa para sus modelos OpenAI. El alcance es
el mismo que el resto de tau: streaming de texto, thinking y tool calls,
reintentos, cancelación y tests offline, sin tocar la CLI ni el formato de
sesiones.

## Implementación

### Módulo

- `src/ai/openai_responses.c` y `src/ai/openai_responses.h` forman parte de
  `tau_core`.
- Transporte idéntico al de `openai-completions`: `tau_sched` + `tau_http` +
  `tau_sse`, mismos timeouts, reintentos con `Retry-After`/`Retry-After-MS`,
  cancelación cooperativa y el mismo orden de limpieza.
- Registrado en `src/ai/provider.c` como `{"openai-responses", ...}`.

### Request

- `POST <base>/responses` (acepta una base que ya termine en `/responses`).
- `model`, `stream:true`, `store:false`, `max_output_tokens` (o 1024 por
  defecto), `temperature` cuando se pide.
- `instructions` con el `system_prompt` más los mensajes `system` unidos.
- `input` con items tipados:
  - usuario: `input_text` e `input_image` (`detail:"auto"`, URL `data:` en
    base64);
  - asistente: `message`/`output_text` por bloque de texto y `function_call`
    (`call_id`, `name`, `arguments`) por tool call;
  - resultado de tool: `function_call_output` con string, o un array
    `input_text`/`input_image` cuando hay imágenes.
- `tools` como `{"type":"function","name",...,"parameters"}`.
- `reasoning`: `{"effort","summary":"auto"}` para niveles
  `minimal`/`low`/`medium`/`high` (`xhigh`/`max` se mapean a `high`), y
  `{"effort":"none"}` para `off`.

### Streaming

Eventos soportados, indexados por `output_index`:

- `response.created` fija `response_id`.
- `response.output_item.added` abre el bloque según `item.type`
  (`reasoning` → thinking, `message` → texto, `function_call` → tool call).
- `response.output_text.delta` y `response.refusal.delta` → texto.
- `response.reasoning_summary_text.delta` y `response.reasoning_text.delta` →
  thinking; `response.reasoning_summary_part.done` separa resúmenes con
  `\n\n`.
- `response.function_call_arguments.delta` / `.done` → argumentos y deltas.
- `response.output_item.done` reemplaza el contenido final del bloque y emite
  `thinking_end`/`text_end`/`toolcall_end`.
- `response.completed` e `response.incomplete`: `usage`, `response_id` y stop
  reason (`incomplete` + `max_output_tokens` → `length`; otro `incomplete` →
  error con el motivo; con tool calls → `tool_use`).
- `response.failed` y `error` → evento de error con `código: mensaje`.
- `[DONE]` cierra solo si llegó un evento terminal; si no, es error
  (`stream ended before terminal response event`). El mismo chequeo corre al
  cerrar el cuerpo HTTP.

`usage.input_tokens` incluye cacheados: se reportan por separado en
`cache_read`/`cache_write`, igual que pi.

### Catálogo

- `openai/gpt-5` pasa a `api:"openai-responses"` (es un modelo de razonamiento
  y pi lo sirve por Responses). `openai/gpt-4.1` y DeepSeek siguen en
  `openai-completions`.

## Límite aceptado

- **No se reenvían items de razonamiento.** tau guarda solo el `call_id` de la
  tool call; una conversación Responses stateless necesita los ids pareados
  `rs_*`/`fc_*` y `encrypted_content`. Se omiten los bloques de thinking en el
  `input` para que los turnos múltiples sigan siendo válidos. Consecuencia: el
  modelo no recibe su razonamiento previo en el siguiente turno.
  **Resuelto en `RESUMEN-52.md`.**
- No hay `tool_search`, codemode ni Azure/Vertex todavía.

## Tests

`test/test_openai_responses.c` (115 checks):

- stream de texto con `response.completed`, usage con cacheados y request
  (`instructions`, `input`, `reasoning`, `max_output_tokens`);
- reasoning + tool call con deltas de argumentos y `output_item.done`;
- request con imagen de usuario, tool call de assistant y tool result con
  texto+imagen;
- `response.incomplete` por `max_output_tokens` → `length`;
- `response.failed` con `código: mensaje`;
- stream sin evento terminal → error;
- cancelación cooperativa con chunks de 1 byte;
- HTTP 401 con mensaje del proveedor;
- reintento 429 → 200 con `Retry-After-MS: 0`;
- validación de argumentos inválidos.

Además, `test_provider` verifica el registro y `test_model` fija que `gpt-5`
usa `openai-responses`.

## Verificación

- Debug GCC: 84/84 tests.
- Release GCC: 84/84.
- Clang ASan/UBSan+LSan (`ASAN_OPTIONS=detect_leaks=1`): 84/84.
- `TAU_WITH_LUA=OFF`: 81/81.
- `test_openai_responses`: 115 checks.
- Sin warnings nuevos de compilación.

## Archivos principales

- `src/ai/openai_responses.c`, `src/ai/openai_responses.h`
- `src/ai/provider.c`, `src/ai/model.c`
- `CMakeLists.txt`
- `test/test_openai_responses.c`, `test/test_provider.c`, `test/test_model.c`
- `TODO.md`, `PLAN-1.md`, `docs/PORT-PLAN.md`, `README.md`

## Publicación

Commit: `d41a94a feat(ai): add openai-responses provider`, pusheado a `main`.
Verificación local completa; falta la confirmación de los seis jobs de CI.

## Pendiente de M7 (alcance confirmado 2026-11-04)

Solo servicios compatibles con las APIs de OpenAI y Anthropic, con API key:

- endpoints compatibles arbitrarios (settings + CLI) para OpenRouter, Groq,
  Together, Fireworks, Ollama, vLLM, LM Studio y proxies;
- Azure OpenAI (reutiliza este módulo con `api-key`, `api-version` y URL de
  deployment);
- replay de razonamiento (`rs_*`/`fc_*` pareados) para mejorar el multi-turno;
- catálogo y `--list-models` para modelos custom, con búsqueda difusa;
- paridad del API Anthropic que usan los proxies: `cache_control`, headers
  beta y `stop_sequences`.

Google, Vertex, Mistral nativo, Bedrock, Codex, OAuth y Copilot quedan
documentados como futuro con sus bases en `TODO.md`; no se implementan ahora.
