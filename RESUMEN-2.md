# RESUMEN-2 - Trabajo realizado

Fecha: 2026-10-23
Repositorio: `/home/shifty/AI-DEV/pi-port/tau`
Referencia de origen: `/home/shifty/AI-DEV/pi-port/pi` (commit `42cb822f1`)

Continuación posterior: `RESUMEN-3.md`.

## 1. Relación con RESUMEN-1

`RESUMEN-1.md` dejó registrados M0, M1, la base de M2 (tipos, catálogo, auth y
`faux`) y el adaptador Anthropic. Este documento cubre el tramo posterior: el
adaptador OpenAI, la vtable/registro de proveedores, el storage de auth en
archivo, `tau --print`, la configuración request-side de thinking y el estado
exacto del repositorio.

El alcance sigue siendo **non-interactive**: `--print`, `--mode json`, RPC y API
C embebida. La TUI continúa diferida.

## 2. Commits y estado Git

Historial relevante:

- `7f7341e` - `feat: bootstrap tau C99 core, tests, and CI` (M0).
- `5fae054` - `feat: add tau I/O runtime, HTTP, SSE, and crypto helpers` (M1).
- `b19dbf2` - `feat: add AI types, model catalog, auth, and faux provider`
  (base M2).
- `83cab9a` - `feat: add streaming Anthropic Messages adapter`.

El trabajo de OpenAI se cerró en `e32a159`
(`feat: add streaming OpenAI Completions adapter`), junto con la actualización
de documentación y este resumen. Antes de ese commit, `HEAD` era `83cab9a`.
Después del commit el árbol quedó limpio y `HEAD` es `e32a159`.

Archivos del cierre:

- `CMakeLists.txt` (agrega `src/ai/openai.c` a `tau_core`).
- `src/ai/openai.c`
- `src/ai/openai.h`
- `test/test_openai.c`
- `README.md`, `PLAN-1.md`, `RESUMEN-1.md`, `docs/PORT-PLAN.md` y
  `RESUMEN-2.md` actualizados.

Verificación posterior al commit: `ctest --test-dir build` vuelve a dar
**30/30**. No quedaron cambios sin commitear.

## 3. Base M2 ya consolidada

Archivos existentes y commiteados:

- `src/ai/types.[ch]`: roles, contenido normalizado (texto, thinking, imagen,
  tool call, tool result), usage, stop reasons, mensajes y eventos. Helpers de
  ownership y nombres compatibles con `pi` (`toolResult`, `toolUse`, etc.).
- `src/ai/model.[ch]`: parser `provider/id[:thinking]`, niveles
  `off/minimal/low/medium/high/xhigh/max`, catálogo embebido inicial de
  Anthropic/OpenAI y lookup por provider/id.
- `src/ai/auth.[ch]`: precedencia clave explícita > variable de entorno; mapeo
  para Anthropic, OpenAI, OpenRouter, Google, Groq, Mistral, DeepSeek y xAI.
  Los secretos no se loguean.
- `src/ai/faux.[ch]`: proveedor determinista con eventos
  start/text/toolcall/done y modo error, para tests sin red.
- `src/cli/main.c`: `tau models list` y ayuda del comando.
- Tests: `test_ai_types`, `test_model`, `test_auth`, `test_faux`,
  `cli_models_list`, `cli_models_unknown`.

Decisiones vigentes:

- C99 estricto + POSIX.1-2008; sin C11 `threads.h`, `stdatomic.h` ni
  `_Alignof`.
- Reactor `poll` de un solo hilo; `libcurl` multi para HTTP.
- `tau_str`/`tau_buf` son dueños de su buffer; las vistas `(ptr, len)` no.
- Nada de `abort()`/`exit()` para errores de runtime.
- Tests offline, solo con servidores locales en `127.0.0.1`.

## 4. Adaptador Anthropic (commit `83cab9a`)

Archivos:

- `src/ai/anthropic.[ch]`
- `test/test_anthropic.c`

Implementación:

- Función síncrona `tau_ai_anthropic_stream()`. Crea y posee `tau_sched`,
  `tau_http` y `tau_sse`, ejecuta el reactor y emite eventos normalizados.
- `POST /v1/messages`, header `x-api-key`, `anthropic-version`, body JSON.
- Streaming de texto, thinking y tool calls (`content_block_*`,
  `message_delta`, `message_stop`, `ping`, `error`).
- Soporte de imágenes y tool results en el request; tool calls en el request
  del assistant.
- Uso de `usage`, stop reasons y `response_id`.
- Errores HTTP: status >= 400, parseo de `error.message` del body y emisión de
  `TAU_AI_EVENT_ERROR`.
- Endurecimiento agregado: errores de append propagados, validación de
  header de auth, `tau_sse_end()` para flush del último evento SSE, manejo de
  errores de scheduler y de asignaciones de tool calls/thinking.

Tests de `test_anthropic`:

- Texto completo.
- Thinking + tool call.
- Error HTTP 400.
- Opciones inválidas.

## 5. Adaptador OpenAI (sin commitear)

Archivos:

- `src/ai/openai.[ch]`
- `test/test_openai.c`
- `CMakeLists.txt` modificado para compilar `openai.c`.

API pública:

```c
typedef struct {
	const char *model;
	const char *api_key;
	const char *base_url;
	const char *system_prompt;
	const tau_ai_message *messages;
	size_t message_len;
	uint32_t max_tokens;
	double temperature;
	bool has_temperature;
	tau_ai_event_cb on_event;
	void *ctx;
	uint32_t timeout_ms;
} tau_ai_openai_options;

int tau_ai_openai_stream(const tau_ai_openai_options *options, tau_err *err);
```

Comportamiento implementado:

### Request

- `POST {base}/chat/completions` con `Authorization: Bearer <key>`,
  `content-type: application/json` y `accept: text/event-stream`.
- Base por defecto: `https://api.openai.com/v1`; se le agrega
  `/chat/completions`. Si la base ya termina en `/chat/completions`, se usa
  tal cual. Se maneja base con `/` final.
- Body: `model`, `max_tokens` (default 1024), `stream: true`,
  `stream_options.include_usage: true`, `temperature` opcional y `messages`.
- `system_prompt` y mensajes de rol `system` se combinan en un mensaje
  `system` al inicio.
- Mensajes `user`: texto simple o arreglo multimodal cuando hay imágenes;
  cada imagen se serializa como data URL
  `data:<mime>;base64,<datos>`.
- Mensajes `assistant`: texto + `tool_calls` con
  `{id, type: "function", function: {name, arguments}}`.
- Mensajes `tool_result`: se emite un mensaje `role: "tool"` por cada tool
  result, con `tool_call_id` y `content` de texto.
- El contenido `thinking` no se reenvía al request de OpenAI.

### Streaming

- Parseo de `data: {...}` y `data: [DONE]`.
- `choices[0].delta.content` -> contenido `TEXT`.
- `choices[0].delta.reasoning_content` o `.reasoning` -> contenido `THINKING`.
- `choices[0].delta.tool_calls` -> tool calls por `index`, acumulando
  `arguments` y actualizando `id`/`function.name` si llegan en chunks
  posteriores.
- `finish_reason` mapeado a `TAU_AI_STOP_STOP`, `LENGTH`, `TOOL_USE` o
  `ERROR` (`content_filter`).
- `usage`: `prompt_tokens`, `completion_tokens` y
  `prompt_tokens_details.cached_tokens`.
- Secuencia de eventos: `START`, `TEXT_START/DELTA/END`,
  `THINKING_START/DELTA/END`, `TOOLCALL_START/DELTA/END`, `DONE` o `ERROR`.
- Al cerrar un tool call sin argumentos, `arguments_json` se normaliza a `"{}"`.
- Si el stream termina sin `[DONE]`, se emite error de proveedor. Si termina
  normalmente, se llama `tau_sse_end()` para flush del último evento SSE.
- HTTP >= 400: parseo de `error.message` y emisión de `ERROR`.
- Header de auth con validación de longitud; timeout total default 120 s.
- No hay todavía configuración request-side de reasoning/thinking, retries ni
  backoff.

## 6. Tests y verificación

Total actual: **30 tests CTest**.

Tests nuevos de OpenAI (`test_openai`, 5 casos):

- `test_text_stream`: texto, usage, response id, modelo, provider, path y body
  del request.
- `test_reasoning_tool_stream`: reasoning, texto, tool call acumulado,
  `finish_reason: "tool_calls"`, usage y contenido final.
- `test_request_shapes`: mensaje user con imagen, assistant con tool call y
  mensaje tool result; valida `image_url`, data URL, `tool_calls`,
  `tool_call_id` y argumentos en el body.
- `test_http_error`: HTTP 401 con `error.message`; verifica evento `ERROR`.
- `test_invalid`: opciones nulas o incompletas.

Verificación ejecutada después de agregar OpenAI y el quinto test:

- Debug GCC: **30/30**.
- Release GCC: **30/30**.
- Debug Clang: **30/30**.
- ASan/UBSan+LSan (Clang): **30/30**.

Comandos relevantes:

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

Todo test usa solo `127.0.0.1`; no hay red externa.

## 7. Decisiones e incidentes de este tramo

- `tau_http` llama `on_complete` con un `tau_err` no nulo incluso en éxito;
  los adaptadores comprueban `err->code != TAU_OK` y luego `status >= 400`.
- Se agregó flush con `tau_sse_end()` al completar HTTP para no perder el
  último evento SSE si el servidor no manda la línea en blanco final.
- Los errores de `tau_str_append` y de crecimiento de contenido ahora se
  propagan como `TAU_AI_EVENT_ERROR`; antes podían ignorarse.
- En OpenAI los argumentos de tool calls usan `content->text_len` como
  contador acumulado del JSON parcial. Al cerrar, si quedó vacío se reemplaza
  por `"{}"`.
- El header `Authorization` se construye con `snprintf` y se rechaza si no
  entra en el buffer.
- `tau_sched_run()` recibe solo el scheduler; si se queda sin trabajo devuelve
  `TAU_ERR_STATE`. No intentar pasarle `tau_err`.
- `tau_json` requiere `tau_json_init()` o `{0}`; los adaptadores usan `yyjson`
  directamente para el wire anidado y la construcción mutable del request.
- Liberar todos los `tau_http_handle` antes de `tau_http_free`; `tau_http_free`
  limpia handles activos pero no los structs caller-owned.
- El adaptador Anthropic y OpenAI comparten el mismo patrón de transporte. La
  vtable/registro de proveedores se agregó después del cierre de OpenAI; ver
  sección 11.

## 8. Estado de la documentación

Estado actual de la documentación:

- `README.md`: M2 parcial con Anthropic/OpenAI, registry, auth file,
  `--print`, ejemplos de uso y 33 tests.
- `PLAN-1.md`: OpenAI, vtable, auth `0600` y `--print` marcados como
  implementados; 33 tests (26 unitarios + 7 CLI).
- `RESUMEN-1.md`: resumen histórico de OpenAI/Anthropic con nota de que el
  estado actual está en este documento.
- `docs/PORT-PLAN.md`: estado y progreso de M2 con registry, auth file,
  `--print` y thinking request-side; 33 tests.
- `RESUMEN-2.md`: este documento, fuente de verdad del tramo.

Pendiente real de M2: `--mode json`, fixtures de wire adicionales y
retries/backoff.

## 9. Próximos pasos recomendados

1. Implementar `--mode json` sobre eventos de sesión/agente, no solo eventos
   crudos del proveedor.
2. Agregar retries/backoff y fixtures de wire adicionales.
3. Continuar con M3-M5 según `docs/PORT-PLAN.md`.

## 10. Para retomar rápido

- `HEAD` actual: `e32a159` (`feat: add streaming OpenAI Completions adapter`).
- Hay trabajo posterior sin commitear: provider registry, auth file,
  `--print`, helpers de filesystem privados y thinking request-side.
- La suite pasa en las cuatro configuraciones con 33 tests: Debug GCC,
  Release GCC, Debug Clang y ASan/UBSan+LSan con `detect_leaks=1`.

## 11. Continuación post-commit (sin commitear)

### 11.1 Vtable y registro de proveedores

Archivos nuevos: `src/ai/provider.[ch]` y `test/test_provider.c`.

- `tau_ai_provider` contiene `api`, `state` y una función `stream` con firma
  `(state, request, base_url, on_event, ctx, err)`.
- `tau_ai_provider_find()` registra por API string:
  `anthropic-messages` y `openai-completions`.
- `tau_ai_provider_faux()` construye un proveedor con estado `tau_ai_faux`.
- `tau_ai_provider_stream()` valida provider, request y callback, y despacha.
- Los wrappers traducen `tau_ai_request` a las opciones de cada adaptador.
- Tests: lookup, argumentos inválidos, faux, y dispatch HTTP real contra
  servidores locales OpenAI y Anthropic.

### 11.2 Storage de auth en archivo

- Ruta por defecto: `~/.pi/agent/auth.json`.
- Forma: `{"provider":{"type":"api_key","key":"..."}}`; se preservan otros
  proveedores al escribir.
- Precedencia: `--api-key` > archivo > variable de entorno. La función
  histórica `tau_ai_auth_resolve()` conserva explícita > env; la variante con
  archivo es `tau_ai_auth_resolve_with_file()` y `tau_ai_auth_resolve_default()`.
- `tau_ai_auth_store_key()` crea el directorio padre con `0700` y escribe el
  archivo con `0600`; si el archivo ya existía, fuerza el modo.
- Helpers nuevos en `platform/fs`: `tau_fs_mkdir_p_mode()` y
  `tau_fs_write_file_mode()`.
- Tests: precedencia, fallback a env si falta el archivo, persistencia entre
  proveedores y modos `0600`/`0700`.

### 11.3 `tau --print`

- Opciones: `-p`/`--print`, `--model provider/id[:thinking]`, `--system`,
  `--max-tokens`, `--api-key`, `--base-url` y `--faux-text`.
- Sin `--model` usa el modelo por defecto del catálogo.
- `faux` responde `"faux response"` salvo `--faux-text`.
- Salida: solo el texto final del assistant; errores a stderr.
- Códigos: `2` para uso inválido, `1` para error de proveedor/configuración o
  stop `length`/`error`/`aborted`. Un stream sin evento `done` también falla.
- Tests CLI: `cli_print_faux` y `cli_print_usage`.

### 11.4 Thinking request-side

- Anthropic: `thinking_level` agrega
  `"thinking":{"type":"enabled","budget_tokens":N,"display":"summarized"}`.
  Presupuestos: minimal 1024, low 2048, medium 8192, high/xhigh/max 16384. El
  presupuesto se recorta para dejar al menos 1024 tokens de respuesta.
- OpenAI Completions: `thinking_level` agrega `reasoning_effort`; `xhigh` y
  `max` se mapean a `high`, `off` no agrega el campo.
- Tests de body en `test_anthropic` y `test_openai`.

### 11.5 Verificación y estado

- Debug GCC, Release GCC, Debug Clang y ASan/UBSan+LSan: 33/33 en cada una.
- Sin commit: decisión pendiente del usuario. `HEAD` sigue en `e32a159`.
- Pendiente de M2: `--mode json`, retries/backoff y fixtures adicionales.
- Los builds `build/`, `build-release/`, `build-clang/` y `build-san/` están
  ignorados por `.gitignore`.
- Leer `AGENTS.md` antes de tocar código.
- No commitear salvo pedido explícito; stagear rutas explícitas, nunca
  `git add -A` ni `git add .`.
