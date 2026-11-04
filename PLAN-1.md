# PLAN-1 - Plan de acción inmediato

Fecha: 2026-11-04
Estado: M2, M3, M4 y M5 completados para el alcance inicial non-interactive;
M8 está cerrado para ese alcance con el host de extensiones C/Lua, su UI,
comandos `/<name>`, el aislamiento de Lua (cuotas y sandbox) y el cliente MCP
stdio/HTTP streamable con tools y resources. La API asíncrona de tools y
DeepSeek ya están implementados.
`--mode rpc` implementa el bucle JSONL,
prompt/eventos, inspección de sesión, stats,
compactación manual/automática, model switching (`set_model`/`cycle_model`),
creación/cambio/fork/clone de sesión, nombres de sesión, thinking levels, modos
de cola, descubrimiento de comandos, `bash` y `export_html`. La API C estable
está disponible en `include/tau/` con `tau_client`, instalación/export y un test
de consumidor. La respuesta de `prompt` se emite en preflight, el cierre por
señales está implementado, hay un cliente RPC externo en Python, un cliente
TypeScript de pi con shim stdio y un lector de stdin que permite
`steer`/`follow_up`/`abort`/`clear_queue` durante un prompt.
`bash` ya registra `bashExecution`, emite `bash_execution_update` y soporta
`abort_bash` real; los demás comandos se difieren hasta que el run termina.
Las imágenes base64 de RPC y de la API C se normalizan/redimensionan según los
límites del modelo, y la API C expone vistas de imágenes. La CLI
`--print`/`--mode json` acepta adjuntos `@file` de texto e imágenes, y la API C
acepta providers personalizados con respuesta completa y streaming opcional de
texto. Linux y macOS compilan y pasan la suite completa en CI para `d1c1dfb`.
La paridad opcional de HTML está cerrada. El host C/Lua expone
`extension_ui_*` y RPC los traduce a
`extension_ui_request`/`extension_ui_response`. El writer
de stdout usa una cola acotada y un hilo dedicado. Ver `RESUMEN-27.md`,
`RESUMEN-28.md`,
`RESUMEN-29.md`, `RESUMEN-30.md`, `RESUMEN-31.md`, `RESUMEN-32.md`,
`RESUMEN-33.md`, `RESUMEN-34.md`, `RESUMEN-35.md`, `RESUMEN-36.md`,
`RESUMEN-37.md`, `RESUMEN-38.md`, `RESUMEN-39.md`, `RESUMEN-40.md`,
`RESUMEN-41.md`, `RESUMEN-42.md`, `RESUMEN-43.md`, `RESUMEN-44.md`,
`RESUMEN-45.md`, `RESUMEN-46.md`, `RESUMEN-47.md`, `RESUMEN-48.md` y
`RESUMEN-49.md`. M4
(coding core) está cerrado con las siete tools (`read`, `write`, `edit`, `ls`,
`find`, `grep` y `bash`), el núcleo de sesiones JSONL v3 (branching/fork,
descubrimiento de directorio, flags de sesión, migración v1/v2 y extracción de
ramas), compactación
automática y manual, totales de usage/costos por sesión, project trust, skills,
prompt templates y `--mode json`. M3 (agent core) queda cerrado: los callbacks
C síncronos siguen ejecutándose de uno en uno para conservar el orden de
eventos, y la API `start` + `tau_agent_tool_job_complete` permite overlap real
para tools asíncronas.
Este documento es el plan operativo para retomar el trabajo después de una
compactación de contexto.

Documentos relacionados:

- `AGENTS.md`: reglas del repositorio.
- `TODO.md`: lista transparente y operativa de pendientes.
- `docs/PORT-PLAN.md`: plan completo del port (M0-M9).
- `RESUMEN-1.md`: resumen de M0-M2, actualizado con OpenAI.
- `RESUMEN-2.md`: resumen del adaptador OpenAI y cierre de la verificación de
  M2.
- `RESUMEN-3.md`: provider registry, auth file y `--print`.
- `RESUMEN-4.md`: retries/backoff, fixtures de wire y cierre de M2.
- `RESUMEN-5.md`: primera pasada de M3 (agent core).
- `RESUMEN-6.md`: cancelación en vuelo, transforms y tool results estructurados.
- `RESUMEN-7.md`: cierre de M3 y límite de concurrencia.
- `RESUMEN-8.md`: sesiones JSONL v3, eventos JSON y `--mode json`.
- `RESUMEN-9.md`: branching y fork de sesiones.
- `RESUMEN-10.md`: directorio por defecto, nombres y búsqueda de sesiones.
- `RESUMEN-11.md`: flags de sesión en la CLI e historial de la rama activa.
- `RESUMEN-12.md`: migración de sesiones v1/v2 a v3.
- `RESUMEN-13.md`: extracción de una rama a una sesión nueva.
- `RESUMEN-14.md`: selección de tools en la CLI.
- `RESUMEN-15.md`: `--print` sobre el agent loop y flags de sesión.
- `RESUMEN-16.md`: settings, contexto `AGENTS.md`/`CLAUDE.md` y system prompt.
- `RESUMEN-17.md`: compactación automática de contexto.
- `RESUMEN-18.md`: prompt templates y expansión de comandos `/name`.
- `RESUMEN-19.md`: skills, expansión `/skill:name` y sección del system prompt.
- `RESUMEN-20.md`: totales de usage/costos y estadísticas de sesión.
- `RESUMEN-21.md`: project trust, overrides de CLI y store de decisiones.
- `RESUMEN-22.md`: compactación manual y eventos JSON.
- `RESUMEN-23.md`: primera rebanada de RPC JSONL.
- `RESUMEN-24.md`: model switching en RPC.
- `RESUMEN-25.md`: creación, cambio, fork/clone y nombres de sesión en RPC.
- `RESUMEN-26.md`: estado del proyecto, verificación y pendientes antes de la
  pausa.
- `RESUMEN-27.md`: RPC `bash` (sanitización, truncado y archivo completo).
- `RESUMEN-28.md`: RPC `export_html` (transcript estático de la rama activa).
- `RESUMEN-29.md`: API C embebida (`tau_client`), instalación/export y
  consumidor de prueba.
- `RESUMEN-30.md`: RPC prompt preflight, `agent_settled` y cierre por señales.
- `RESUMEN-31.md`: cliente RPC externo en Python y test opcional.
- `RESUMEN-32.md`: verificación macOS, `_DARWIN_C_SOURCE` y paths RPC canónicos.
- `RESUMEN-33.md`: cola idle de `steer`/`follow_up`, `queue_update` y
  `clear_queue`.
- `RESUMEN-34.md`: política de backpressure RPC y prueba de 300 respuestas.
- `RESUMEN-35.md`: lector de stdin, concurrencia de control y paridad opcional
  documentada.
- `RESUMEN-36.md`: paridad de `bashExecution`, streaming, abort real y
  proyección de contexto.
- `RESUMEN-37.md`: paridad HTML autocontenida, temas, Markdown, metadatos y
  renderers de tools.
- `RESUMEN-38.md`: consistencia de `get_state.messageCount` con `get_messages`.
- `RESUMEN-39.md`: proyección de `custom_message`/`branch_summary` en contexto,
  `get_messages`, `messageCount` y HTML.
- `RESUMEN-40.md`: steering/follow-up y vista tipada de mensajes en la API C
  embebida.
- `RESUMEN-41.md`: imágenes base64 en `prompt`/`steer`/`follow_up` por RPC.
- `RESUMEN-42.md`: normalización/redimensionado de imágenes por límites de
  modelo y API C de imágenes.
- `RESUMEN-43.md`: adjuntos `@file`, sniffing de MIME, providers personalizados
  en la API C e interop con el cliente TypeScript de pi.
- `RESUMEN-44.md`: writer de stdout no bloqueante con cola acotada y hilo
  dedicado para CLI y RPC.
- `RESUMEN-45.md`: tools asíncronas con `start`/job, cancelación cooperativa y
  proveedor DeepSeek.
- `RESUMEN-46.md`: host de extensiones C/Lua, ABI versionada, `--extension` y
  tests de carga dinámica/Lua.
- `RESUMEN-47.md`: UI de extensiones C/Lua, `extension_ui_*` en RPC y
  cancelación por abort/EOF/timeout.
- `RESUMEN-48.md`: comandos de extensión C/Lua en CLI y RPC, descubrimiento y
  UI de comandos.
- `RESUMEN-49.md`: cuotas de memoria/instrucciones y sandbox reforzado de Lua.
- `RESUMEN-50.md`: cliente MCP non-interactive stdio/HTTP, tools, resources,
  configuración compatible con pi y tests offline.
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

## 2. Estado actual (M2-M5 completados para el alcance inicial)

### Implementado y verificado

- CMake con C99 estricto (`-Wall -Wextra -Wpedantic -Werror`).
- `src/core/`: `err`, `str`, `buf`, `vec`, `map`, `arena`, `log`, `json`,
  `utf8`, `sched`, `stream`, `http`, `sse`, `base64`, `sha256`, `uuid`.
- `src/platform/posix/`: time, fs, path, proc, random, signal.
- `src/ai/`: `types`, `model` (parser `provider/id[:thinking]` + catálogo),
  `auth` (clave explícita, `~/.pi/agent/auth.json` y env), `faux` (proveedor
  determinista), `provider` (vtable/registro por API), `anthropic` (streaming
  HTTP/SSE con texto, thinking, tool calls y errores HTTP) y `openai`
  (streaming Chat Completions con texto, reasoning, tool calls, imágenes,
  usage y errores HTTP), `retry` (política HTTP, headers `retry-after` y
  clasificación de errores de assistant).
- Retries configurables por request (`max_retries`, `max_retry_delay_ms`) en
  ambos adaptadores, solo antes de emitir el primer evento.
- Reactor `poll` con timers, fd watchers, posts, cancelación y stop.
- `libcurl` multi integrado al reactor; GET/POST, headers, body, proxy,
  timeouts, redirects, streaming y cancelación.
- Parser SSE incremental con límites y flush en EOF.
- Servidor HTTP local de test con respuestas chunked, secuencias y headers.
- Fixtures SSE con procedencia en `test/fixtures/ai/` y test dedicado de wire.
- `src/agent/types.[ch]`: mensajes/eventos del agente, tools, resultados,
  hooks, configuración y modos de cola.
- `src/agent/agent.[ch]`: `Agent` opaco con transcript, colas, abort,
  accessors y helpers de tool result.
- `src/agent/loop.[ch]`: streaming del proveedor, tool calls, steering,
  follow-up, `beforeToolCall`/`afterToolCall`/`finishTurn`, `prepareRequest`,
  `prepareNextTurn` (mensajes/modelo/thinking/tools/contexto), errores y abort.
- Scheduling paralelo de tools con el orden de eventos de `pi`
  (`SSESEE` en el caso de test); los callbacks C síncronos se ejecutan uno por
  uno.
- `tau_ai_request.tools`: Anthropic serializa `input_schema` y OpenAI
  `function.parameters`; `tau_ai_message_copy` permite conservar mensajes
  fuera de los callbacks transitorios.
- `src/coding/tools.[ch]`: `read` (offset/limit, truncado por líneas/bytes,
  rechazo de binarios), `write` (crea directorios padre y sobrescribe), `edit`
  (reemplazos exactos múltiples, unicidad/no solapamiento, BOM y CRLF), `ls`
  (entradas ordenadas y límites), `find` (globs, recorrido recursivo, omite
  `.git`/`node_modules`), `grep` (regex POSIX/literal, contexto, filtros glob,
  límites) y `bash` (stdout/stderr combinados, timeout y truncado por cola).
- `src/coding/bash_exec.[ch]`: ejecución RPC en el cwd de la sesión, salida
  combinada, sanitización ANSI/control/UTF-8, normalización de CR, truncado por
  cola a 2000 líneas/50 KiB, archivo temporal con la salida completa, callback
  de streaming y cancelación por `should_abort`; usa un buffer rodante y no
  acumula toda la salida en memoria.
- `src/coding/export_html.[ch]`: export de la rama activa a un HTML
  autocontenido con CSS/JS inline, tema claro/oscuro, Markdown server-side,
  metadatos de sesión/modelos/tools, renderers para las siete tools,
  `bashExecution`, compaction, branch summary y custom messages, resolución de
  rutas y rechazo de sesiones en memoria o aún no escritas.
- `src/coding/image.[ch]`: detección de MIME por bytes (PNG/APNG, JPEG/JFIF,
  GIF, WebP y BMP), normalización de MIME, decode PNG/JPEG/GIF/BMP, resize con
  `stb_image_resize2`, re-encode PNG/JPEG con límites de payload base64, parseo
  de dimensiones WebP y hints de conversión/dimensiones para el modelo.
  `stb_image`, `stb_image_resize2` y `stb_image_write` están fijados en
  `third_party/stb/`.
- `src/coding/attachments.[ch]`: construcción del mensaje de usuario con
  adjuntos `@file` de texto (envueltos en `<file name="...">`) e imágenes,
  archivos vacíos omitidos, archivos inexistentes/directorios fatales y la misma
  normalización de imágenes que RPC/API C.
- `src/coding/session.[ch]`: sesiones JSONL v3 append-only con header,
  `id`/`parentId`, mensajes, `bashExecution`, `model_change`,
  `thinking_level_change`, `session_info` y `usage`; carga, escritura, flush,
  round-trip de mensajes, branching, fork (incluido en memoria), directorio por
  defecto, nombres generados, nombres de display, `parentSession`, búsqueda por
  cwd/ID, historial de la rama activa, migración v1/v2, extracción de ramas,
  proyección de `bashExecution`, `custom_message` y `branch_summary` a mensajes
  de usuario, y array JSON con roles de agente de `pi` para `get_messages`.
- `src/coding/compaction.[ch]`: estimación de tokens, umbral de compactación,
  selección del punto de corte en límites de turno de usuario, resumen con una
  llamada one-shot al proveedor, append de la entrada `compaction`, ejecución
  manual (`tau_compaction_run`) y serialización JSON del resultado.
- `src/coding/skills.[ch]`: descubrimiento de `SKILL.md` y `*.md` directos
  desde `skills/` global y `.pi/skills`, deduplicación por nombre, frontmatter
  mínimo (`name`, `description`, `disable-model-invocation`), sección XML del
  system prompt y expansión `/skill:name args`.
- `src/coding/prompts.[ch]`: descubrimiento no recursivo de `*.md` en
  `prompts/` global y `.pi/prompts`, frontmatter mínimo, parseo de argumentos
  con comillas y sustitución `$1`/`$@`/`$ARGUMENTS`/defaults/slices.
- `src/coding/events.[ch]`: serialización JSON de eventos de agente, mensajes,
  streaming y tool execution.
- `include/tau/` y `src/api/client.[ch]`: API C estable con `tau_client` opaco,
  `tau_status`/`tau_error`, configuración de modelo/auth/cwd/system prompt/
  sesión/tools, callback de eventos JSON, prompt síncrono, abort, último texto,
  steering/follow-up, prompt/steer/follow-up con imágenes, vista tipada de
  mensajes e imágenes y acceso a la sesión. Crea el agente, las siete tools y
  el provider (faux o wire) internamente; normaliza imágenes con los límites
  del modelo y persiste cada `message_end` en la sesión.
- `src/cli/rpc.[ch]`: bucle RPC JSONL con hilo lector de stdin, cola
  mutex/cond y cola de comandos diferidos; comandos de prompt, abort, estado,
  mensajes, entradas/árbol, stats, comandos disponibles, modelos,
  creación/cambio/fork/clone de sesión, nombres de sesión, thinking levels,
  modos de cola, compactación, auto-retry, `bash`, `export_html` e imágenes
  base64 normalizadas en `prompt`/`steer`/`follow_up`; `bash`
  emite `bash_execution_update`, registra `bashExecution` y atiende
  `abort_bash` real; durante un prompt procesa controles en el callback de
  eventos y difiere el resto; respuestas `success:false`, respuesta de
  `prompt` en preflight, `agent_settled` y cierre por SIGINT/SIGTERM/SIGHUP.
- `src/platform/thread.h` y `src/platform/posix/thread.c`: mutex, condición
  (con espera temporizada), hilo y join sobre pthreads para RPC, stdout y jobs
  de tools asíncronas.
- `src/mcp/mcp.[ch]`: cliente MCP non-interactive con transporte stdio
  (`fork`/`execvp` y pipes) y HTTP streamable (JSON/SSE), configuración
  global/proyecto compatible con pi, tools `direct`/`hidden` y tools de
  resources.
- `src/coding/settings.[ch]`: capas `$TAU_CODING_AGENT_DIR/settings.json` y
  `<cwd>/.pi/settings.json`; `defaultProvider`, `defaultModel`,
  `defaultThinkingLevel`, `defaultTools` (resueltos contra las siete tools),
  umbrales de compactación y `defaultProjectTrust` (sólo global).
- `src/coding/trust.[ch]`: detección de recursos de proyecto que requieren
  trust, lectura de `<agent_dir>/trust.json` y resolución no interactiva con
  override, store y `defaultProjectTrust`.
- `src/coding/resources.[ch]`: descubrimiento de `AGENTS.md`/`CLAUDE.md` desde
  el directorio del agente y los ancestros del cwd, carga de
  `SYSTEM.md`/`APPEND_SYSTEM.md` y composición del system prompt.
- `src/cli/main.c`: `--version`, `--help`, `models list`, `--print` y
  `--mode json` con `--session`, `--session-dir`, `-c`, `--session-id`,
  `--fork`, `--no-session`, `--system-prompt`, `--append-system-prompt`,
  `--no-context-files`, `--approve`/`-a`, `--no-approve`/`-na`, `--skill`,
  `--no-skills`/`-ns`, `--prompt-template`, `--no-prompt-templates`/`-np`,
  `--compact [instructions]`, `--mode rpc` y adjuntos `@file` de texto/imágenes
  para el primer prompt.
- Timestamps de mensajes con `tau_wall_ms()` (Unix ms); duraciones siguen en
  reloj monotónico.
- `third_party/`: `yyjson 0.10.0`, `utf8proc 2.9.0`, `stb_image 2.30`,
  `stb_image_resize2 2.18` y `stb_image_write 1.16` (commit
  `003501f6d7a8668ce8b6d875e34dd97ad0d5d5b5`).
- 76 tests CTest base (49 unitarios + 27 CLI), verdes en Debug/Release GCC,
  Debug Clang y ASan/UBSan+LSan; con Python 3 y Lua se agregan `cli_rpc_python`,
  `cli_rpc_concurrency`, `cli_rpc_bash_abort`, `cli_rpc_bash_context`,
  `cli_rpc_extension_ui` y `cli_rpc_extension_commands`, para 82 tests. Con
  Node >=22 y la fuente de pi se agrega `cli_rpc_pi_client`, para 83 tests.
  macOS clang también compila y pasa la suite en CI para `6a30ac8`, la
  rebanada de MCP, en los seis jobs.
  `test_embedded` compila solo con headers públicos y cubre 188 checks,
  incluidos steering, follow-up, `clear_queues`, la vista tipada de mensajes e
  imágenes, el resize con hint, la omisión de WebP sobredimensionado y
  providers personalizados con tool calls, usage y errores. `test_image` (82
  checks) cubre pass-through, detección de MIME, normalización, resize,
  conversión BMP, WebP pequeño y WebP sobredimensionado, límites y errores.
  `test_attachments` (26 checks) cubre texto, sólo imagen, archivo vacío,
  archivo inexistente y omisión de WebP sobredimensionado. `test_stdout_writer`
  (13 checks) cubre orden, drenaje y cierre del writer. `test_signal` cubre
  instalación/restauración de handlers y `cli_rpc` verifica el orden del prompt
  en preflight, el cierre por SIGTERM,
  las colas idle de `steer`/`follow_up` con `queue_update`/`clear_queue`,
  imágenes base64, su resize con hint y la omisión de WebP sobredimensionado,
  el streaming de `bash` y `bashExecution` en `get_messages`. Los tests CLI
  nuevos cubren `@file` de texto, `@file` de imagen, modo JSON, archivo
  inexistente y rechazo de `@file` en RPC. `rpc_concurrency.py` usa un servidor HTTP local con SSE pausado
  para probar controles e imágenes durante un prompt. `rpc_bash_abort.py` prueba
  la cancelación real y `rpc_bash_context.py` la proyección incluida/excluida.
  `rpc_client.py` es un cliente externo que habla el protocolo JSONL de punta a
  punta y verifica el backpressure escribiendo 300 comandos antes de leer la
  salida. `rpc_pi_client.mjs` usa el `RpcClient` real de pi con un shim stdio,
  provider faux, prompt con imagen, stats y `bash`; se registra sólo si hay Node
  >=22 y la fuente de pi.
- CI Linux gcc/clang, macOS clang y sanitizers; `libcurl` instalado en CI.
  En Apple se define `_DARWIN_C_SOURCE` para exponer `mkdtemp()`.

### Comportamiento de M3

- Los callbacks C síncronos se serializan para conservar el orden de eventos.
  `TAU_AGENT_TOOL_PARALLEL` mantiene el scheduling de `pi`, y la API
  `start` + `tau_agent_tool_job_complete` permite overlap real para tools
  asíncronas.

### Divergencias de M4

- La compactación no parte turnos: elige el mensaje de usuario más cercano
  hacia atrás como `firstKeptEntryId`. La automática corre antes del prompt y
  no emite un evento JSON propio en `--mode json`; en RPC sí emite
  `compaction_start`/`compaction_end` con `reason:"threshold"`. La manual se
  expone como `--compact [instructions]` y emite
  `compaction_start`/`compaction_end`. El comando interactivo `/compact` sigue
  diferido.
- El frontmatter de prompt templates soporta `description` y `argument-hint`
  como pares `clave: valor`; no se implementa YAML completo. Los templates
  sólo se expanden desde la CLI (`/name args`), no se anuncian como comandos
  interactivos.
- El frontmatter de skills soporta `name`, `description` y
  `disable-model-invocation` como pares `clave: valor`. No se leen
  `.gitignore`/`.ignore`/`.fdignore`, no se emiten diagnósticos de validación
  de nombre/descripción y no se implementa la clave `skills` de settings. Los
  `*.md` directos requieren `description`. Un error de E/S al leer una skill es
  fatal; `pi` emite un diagnóstico y continúa.
- Los contadores de tokens de `tau_session_stats_get` saturan en `UINT64_MAX`
  en vez de desbordar. Los totales de usage/costos agregan todas las entradas
  de la sesión, incluidas las compactadas, igual que `pi`.
- El modo non-interactive no muestra el prompt de project trust ni escribe
  `trust.json`: `--approve`/`--no-approve` son overrides por corrida. Si no hay
  decisión guardada y `defaultProjectTrust` es `ask`, el proyecto queda
  untrusted. El store es de sólo lectura y un JSON inválido es fatal.
- Project trust controla `.pi/settings.json`, `.pi/SYSTEM.md`,
  `.pi/APPEND_SYSTEM.md`, `.pi/skills` y `.pi/prompts`. `AGENTS.md`/`CLAUDE.md`
  se cargan siempre, igual que `pi`. Las rutas explícitas `--skill` y
  `--prompt-template` también se cargan siempre.
- El detector de trust revisa las entradas de `.pi` que `pi` marca como
  trust-requiring (incluidas `mcp.json`, `extensions` y `themes`), pero no
  implementa `.agents/skills` en ancestros.

### Divergencias de M5

- Durante un prompt, `steer`, `follow_up`, `abort`, `clear_queue` y `prompt`
  con `streamingBehavior` se atienden en el siguiente callback de evento del
  agente. Los demás comandos se difieren hasta que el run termina para
  conservar el orden. `pi` rechaza un `prompt` sin `streamingBehavior` mientras
  el agente está ocupado; `tau` lo difiere (divergencia deliberada). Si el
  provider aún no envió el primer evento SSE, `abort` espera a ese evento.
- La respuesta de `prompt` se emite en preflight, antes de `agent_start`, y
  `agent_settled` se emite después del run (también si falla o se aborta). Si el
  run falla después de aceptar el prompt, no se envía una segunda respuesta de
  error; los eventos del agente llevan el fallo.
- `SIGINT`, `SIGTERM` y `SIGHUP` se manejan con `sigaction` y un flag
  `sig_atomic_t`; `SIGPIPE` se ignora y el hilo escritor convierte un stdout
  cerrado en error de I/O, que despierta al bucle RPC. Una señal durante un
  prompt se comprueba en el callback de eventos y aborta el agente en ese
  límite.
- `bash` registra entradas `bashExecution` compatibles con `pi`, emite
  `bash_execution_update` con el `id` de la petición y usa un buffer rodante.
  `get_messages` devuelve mensajes con la forma de agente de `pi`, incluidas
  las entradas `bashExecution` excluidas; el contexto del modelo omite las
  excluidas y proyecta las demás a texto de usuario. `abort_bash` mata el grupo
  de procesos y conserva la salida parcial. No se emite un evento
  `bash_execution_end` separado porque `pi` tampoco lo hace: la respuesta
  `bash` contiene el resultado final.
- `get_messages` y `get_state.messageCount` usan la misma proyección:
  `message`, `bashExecution`, `custom`, `branchSummary` y
  `compactionSummary`, tras aplicar `firstKeptEntryId`. Ver `RESUMEN-38.md` y
  `RESUMEN-39.md`.
- `export_html` genera un transcript autocontenido de la rama activa con
  template/JS propio, tema claro/oscuro, Markdown, metadatos de sesión/modelos/
  tools, renderers de las siete tools, `bashExecution`, compaction, branch
  summary y custom messages (texto e imágenes). No reproduce el DOM interactivo
  exacto de `pi` ni los renderers de tools personalizados/extensiones. Las rutas relativas se resuelven contra el
  cwd del proceso y las sesiones en memoria o aún no escritas se rechazan con
  los mensajes de `pi`.
- `switch_session` rechaza sesiones cuyo cwd guardado difiere del cwd del
  proceso, porque el runtime C no rebindea tools ni system prompt a otro cwd.
  `pi` sí permite el cambio y reconstruye el runtime.
- `new_session`, `switch_session`, `fork` y `clone` conservan el modelo y el
  thinking level actuales; no restauran el último `model_change` /
  `thinking_level_change` de la rama, a diferencia de `pi`.
- Los reemplazos de sesión no emiten `session_start`/`session_shutdown` en RPC;
  sólo `set_session_name` emite `session_info_changed`.
- `get_available_models` incluye el modelo actual, los modelos del catálogo cuyo
  proveedor tiene credenciales resolubles y `faux`; los costos se serializan en
  cero porque el catálogo C no almacena precios. `set_model` valida esa misma
  lista y `cycle_model` recorre el catálogo en orden estable. No se soportan
  scopes de modelos (`--models`), por lo que `isScoped` siempre es `false`.
- `get_commands` marca todos los recursos como `scope:"project"` y
  `origin:"top-level"` porque el runtime no conserva la procedencia detallada.
- `set_auto_retry` guarda el flag, pero el agente no configura reintentos
  automáticos a nivel de loop en esta rebanada.
- `get_state` publica `isStreaming` según el run activo y
  `pendingMessageCount` como la suma de las colas RPC. Como las lecturas se
  difieren durante un prompt, el estado en vuelo normalmente se observa sólo
  desde fuera del run.
- La API C embebida (`include/tau/`) expone un `tau_client` opaco con prompt
  síncrono, eventos JSON, sesión opcional, `tau_client_steer`,
  `tau_client_follow_up`, `tau_client_clear_queues`, variantes con imágenes
  (`tau_client_prompt_images`, `tau_client_steer_images`,
  `tau_client_follow_up_images`), una vista tipada de mensajes e imágenes
  (`tau_client_message_at`, `tau_client_message_image_at`) y providers
  personalizados con `provider_fn`/`provider_ctx`. El provider personalizado
  devuelve una respuesta completa (texto, tool calls, stop reason, usage y
  error) y puede emitir deltas de texto con `emit_text`/`emit_ctx`; no hay
  streaming de tool calls ni de thinking. Solo se permite un prompt a la vez. Una sesión existente debe tener el mismo cwd que
  el cliente.
- `rpc.h` sigue siendo una interfaz interna de la CLI, no un ABI público.

### Pendientes (M5+)

Estado actual: 89/89 en local (extensiones C/Lua, UI, comandos, MCP,
`openai-responses`, replay de razonamiento, búsqueda de modelos, `models.json`
y keyless), 89/89 con ASan/UBSan+LSan y 86/86 con `TAU_WITH_LUA=OFF`; CI verde
en los seis jobs para `6a30ac8`. `openai-responses` está publicado en `d41a94a`
(CI pendiente de confirmar); el replay y la búsqueda están publicados en
`bdda536` (ver `RESUMEN-52.md`). La auditoría del 2026-11-04 corrigió el replay
de thinking de Anthropic, el pareo de tools al abortar y bordes de
`openai-responses` (ver `RESUMEN-53.md`, publicada en `2e39987`) y
Ollama/llama.cpp quedaron de primera clase con `models.json` y keyless (ver
`RESUMEN-54.md`). M8 queda cerrado para el alcance non-interactive y M7 ya
tiene sus piezas prioritarias.
La lista transparente y operativa vive en `TODO.md`.

Prioridad confirmada (2026-11-04): **DeepSeek, Ollama y llama.cpp**. DeepSeek
está completo y Ollama/llama.cpp ya son de primera clase (`models.json`,
keyless, modelos custom en el catálogo, límites por modelo, trust). El resto de
servicios compatibles (Azure, OpenRouter, Groq, Together, Fireworks, Google,
Vertex, Mistral, Bedrock, Codex, OAuth) queda a futuro con sus bases
documentadas. Orden propuesto:

1. ~~Ollama/llama.cpp de primera clase~~ (hecho, `RESUMEN-54.md`). Queda pulido
   opcional: `/v1/models`, smoke real, overrides de providers built-in y
   keyless en la API C. `TODO.md` 2.
2. Paridad del API Anthropic para proxies (`cache_control`, beta headers,
   `stop_sequences`, interleaved thinking). `TODO.md` 1.
3. Cerrar riesgos residuales: e2e de Responses con tool call, compatibilidad
   local de `stream_options`, firma Anthropic y smoke DeepSeek. `TODO.md` 3.
4. Confirmar CI de `d41a94a`, `bdda536`, `2e39987` y `3df5979`
   (`models.json`). `TODO.md` 4.
5. M6 (TUI) y M9 (plataformas) quedan como frentes separados y a futuro.

La API C ya incluye steering/follow-up, acceso tipado a mensajes e imágenes y
providers personalizados (ver `RESUMEN-40.md`, `RESUMEN-42.md` y
`RESUMEN-43.md`). `branch_summary`/`custom_message` también están integrados en
la proyección de contexto, `get_messages`, `messageCount` y `export_html` (ver
`RESUMEN-39.md`). Las imágenes base64 de RPC y de la API C ya se
normalizan/redimensionan según los límites del modelo (ver `RESUMEN-41.md` y
`RESUMEN-42.md`). La CLI acepta adjuntos `@file` de texto e imágenes (ver
`RESUMEN-43.md`).

## 3. M2 - pi-ai fase 1 (cerrado)

Objetivo cumplido: hablar con Anthropic y OpenAI, streamear eventos
normalizados, reintentar fallos transitorios y exponer un `tau --print` mínimo
contra un proveedor real o un `faux` local. Las subsecciones siguientes quedan
como registro del diseño implementado.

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

Objetivo:

- `src/agent/types.[ch]`: contexto, mensajes de agente, tools, eventos,
  callbacks de hooks y política de colas.
- `src/agent/loop.[ch]`: `tau_agent_loop` y `tau_agent_loop_continue` con
  streaming del proveedor, tool calls, steering, follow-up y abort.
- `src/agent/agent.[ch]`: estado (`messages`, `tools`, `model`, `is_streaming`,
  `error_message`), subscripción y API de prompt/continue.
- Tests con `faux` que comparen la secuencia exacta de eventos
  `agent_start`, `turn_start`, `message_start`, `message_update`,
  `message_end`, `tool_execution_*`, `turn_end` y `agent_end`.
- Scheduling secuencial y paralelo; el modo paralelo sigue el orden de eventos
  de `pi`, serializa los callbacks síncronos y permite jobs asíncronos con
  `start`.

Progreso 2026-10-23:

- `Agent` opaco con transcript propio, acceso de solo lectura, `abort`,
  `is_streaming`, steering/follow-up y `continue` que drena las colas cuando el
  último mensaje es del asistente, igual que `pi`.
- Modos de cola `one-at-a-time` (default, igual que `pi`) y `all`.
- `tau_agent_loop` emite `agent_*`, `turn_*` y `message_*`; los updates del
  proveedor se reenvían con el evento AI original.
- Tool calls: búsqueda por nombre, validación de `required` y tipos de primer
  nivel, `beforeToolCall` (block/terminate y reemplazo de argumentos sin
  revalidar), `afterToolCall` (override), `tool_execution_update`, errores y
  `terminate`.
- `TAU_AGENT_TOOL_PARALLEL`: todos los calls se preparan primero, los results
  inmediatos terminan durante la preparación y los preparados terminan antes de
  agregar los mensajes en orden. La capacidad del transcript se reserva para
  evitar invalidar el assistant al agregar results.
- `TAU_AGENT_TOOL_EXEC_SEQUENTIAL` en una tool fuerza todo el batch a modo
  secuencial, incluso con `tool_mode=TAU_AGENT_TOOL_PARALLEL`, como
  `executionMode` de `pi`. `TAU_AGENT_TOOL_EXEC_INHERIT` es el default.
- `prepare_arguments` normaliza el JSON de argumentos antes de la validación y
  del `beforeToolCall`, equivalente a `prepareArguments` de `pi`; el buffer
  preparado se libera al terminar el call.
- `transform_context` filtra, reordena o reemplaza `request->messages` por
  request antes de `prepare_request`, equivalente a `transformContext` de `pi`.
  No hay `convertToLlm` porque el transcript ya almacena `tau_ai_message`.
- `prepare_request` ajusta provider/model/messages/tools/prompt/keys/sampling
  por request. `prepare_next_turn` agrega mensajes copiados y reemplaza
  modelo/thinking/tools/contexto de forma persistente antes del siguiente
  turno; el poll de steering ocurre después del hook, como `pi`. El contexto
  reemplazado afecta los requests sin borrar el transcript público.
- `finishTurn` con `default`/`continue`/`end`, incluido en errores de
  proveedor; abort se evalúa antes y después de cada tool.
- Abort cooperativo en vuelo: `tau_ai_request.should_abort` permite a los
  adaptadores Anthropic/OpenAI cortar el stream en el siguiente evento SSE,
  emitir `TAU_ERR_CANCELED` y no reintentar. Un stream custom recibe el mismo
  callback y puede cancelar del mismo modo.
- Tool results de texto con `is_error`, `duration_ms` y `details_json`
  retenido en el result (no se serializa al proveedor). También aceptan partes
  ordenadas de texto/imagen; Anthropic las serializa como bloques y OpenAI como
  partes de `content`.
- Tests de stop `length` (no ejecuta tools y genera results de error),
  terminación de todo el batch y batch mixto que continúa, orden de
  `finishTurn` antes de `turn_end` con tool results ya persistidos, steering
  encolado durante `prepare_next_turn` y request context-only cuando
  `finishTurn` pide continuar sin tools ni colas.
- `tau_agent_loop_continue` rechaza transcript vacío, solo-system y último
  mensaje assistant, con los mismos casos que `pi`.
- 423 checks en `test_agent`, 217 en `test_coding_tools`; 37 CTest en las cuatro
  configuraciones.

M3 cerrado. El scheduling paralelo y el orden de eventos siguen a `pi`; los
callbacks síncronos se serializan y la API asíncrona cubre los escenarios de
overlap real de `packages/agent/test/agent-loop.test.ts`.

Criterios de cierre (cumplidos):

- Orden de eventos idéntico a `pi` en escenarios con steering y follow-up.
- Tool calls desconocidas, argumentos inválidos, `beforeToolCall` bloqueante y
  `afterToolCall` con overrides generan results equivalentes.
- Abort produce `stop_reason=aborted`, cancela el request en vuelo y termina
  sin ejecutar tools pendientes.
- Cuatro configuraciones de build en verde.

### M4 - Coding core

Progreso: las siete tools integradas, el núcleo de sesiones JSONL v3 con
branching/fork, descubrimiento de directorio, flags de sesión en la CLI,
migración v1/v2, extracción de ramas, filtrado de tools, `--print` unificado,
`--mode json`, settings por capas, contexto `AGENTS.md`/`CLAUDE.md`, system
prompt, compactación automática y manual, totales de usage/costos, project
trust, skills y prompt templates están implementados y testados. Siguiente:
RPC y API C.

- Sesiones JSONL v3, árbol, ramas, fork/clone, migración.
- System prompt, AGENTS/CLAUDE, skills, prompt templates, settings, trust.
  (AGENTS/CLAUDE, settings, system prompt, skills, prompt templates y trust
  hechos)
- Tools `read`, `write`, `edit`, `bash`, `ls`, `grep`, `find`.
- Compactación automática (hecha), manual (hecha), usage/costos (hechos),
  modos `text`/`print`/`json` y `--compact [instructions]`.

### M5 - RPC y API C

Estado: completado para el alcance inicial (2026-10-28); quedan follow-ups
opcionales. El bucle JSONL y la superficie inicial de comandos están
implementados, incluidos `bash` con `bashExecution`/streaming/abort real,
`export_html` autocontenido con temas/Markdown/renderers, la respuesta de
`prompt` en preflight, el cierre por señales, un cliente RPC externo en Python,
un cliente TypeScript de pi con shim stdio, la cola idle de
`steer`/`follow_up` con `queue_update`/`clear_queue`, imágenes base64
normalizadas en `prompt`/`steer`/`follow_up` y el procesamiento de controles
durante un prompt. La API C estable está disponible en `include/tau/`, se
instala/exporta con `find_package(tau)` y añade steering/follow-up, imágenes,
una vista tipada de mensajes y providers personalizados. La CLI
`--print`/`--mode json` acepta adjuntos `@file`. Linux compila y pasa 83 tests
en local, incluidos los de extensiones C/Lua, UI, comandos y MCP; macOS sigue
verde en CI para `6a30ac8`. El writer de stdout usa una cola acotada
de 16 MiB y un hilo dedicado; stdin se drena en un hilo lector (ver
`RESUMEN-34.md`, `RESUMEN-35.md`,
`RESUMEN-36.md`, `RESUMEN-37.md`, `RESUMEN-38.md`, `RESUMEN-39.md`,
`RESUMEN-40.md`, `RESUMEN-41.md`, `RESUMEN-42.md`, `RESUMEN-43.md`,
`RESUMEN-44.md`, `RESUMEN-45.md`, `RESUMEN-46.md`, `RESUMEN-47.md`,
`RESUMEN-48.md`, `RESUMEN-49.md` y `RESUMEN-50.md`). Ver `RESUMEN-27.md` a
`RESUMEN-50.md` para el estado y los pendientes ordenados.

- 33 comandos RPC, eventos, `extension_ui_*` y comandos de extensión para el
  host C/Lua. (hecho; `bash`, `export_html`, la UI y los comandos de extensión
  están cubiertos)
- Backpressure stdout. (hecha: cola acotada de 16 MiB con hilo escritor y
  callback de fallo; CLI y RPC usan el mismo módulo de writer; prueba de 300
  respuestas y cierre de stdout; stdin usa una cola con hilo lector; ver
  `RESUMEN-34.md`, `RESUMEN-35.md` y `RESUMEN-44.md`)
- Concurrencia de control durante un prompt. (hecha: `steer`, `follow_up`,
  `abort`, `clear_queue` y `prompt` con `streamingBehavior`; ver
  `RESUMEN-35.md`)
- Imágenes base64 en `prompt`/`steer`/`follow_up`, incluidas colas idle y
  durante un prompt, persistencia y `get_messages`, normalizadas a los límites
  del modelo. (hecha; ver `RESUMEN-41.md` y `RESUMEN-42.md`)
- Adjuntos `@file` en `--print`/`--mode json` para texto e imágenes. (hecha;
  ver `RESUMEN-43.md`)
- Paridad de `bash`. (hecha: `bashExecution`, `bash_execution_update`, abort
  real y buffer rodante; ver `RESUMEN-36.md`)
- Paridad HTML. (hecha: template autocontenido, temas, Markdown, metadatos,
  renderers de tools, `bashExecution`, compaction, branch summary y custom
  messages; ver `RESUMEN-37.md` y `RESUMEN-39.md`)
- API C estable en `include/tau/` con steering/follow-up, imágenes, vista
  tipada de mensajes y providers personalizados. (hecha; ver `RESUMEN-40.md`,
  `RESUMEN-42.md` y `RESUMEN-43.md`)
- Cliente de prueba de `pi` apuntando a `tau`. (hecho: `test/rpc_pi_client.mjs`
  con el `RpcClient` real, shim stdio, provider faux, imagen, stats y `bash`;
  test opcional `cli_rpc_pi_client` con Node >=22 y la fuente de pi; ver
  `RESUMEN-43.md`)

## 5. Decisiones y supuestos

1. **C99 + POSIX.1-2008**, no C11. Sin `stdatomic.h` ni `threads.h`.
2. **Un hilo dueño del agente** para I/O. El hilo principal conserva agente,
   sesión, providers y tools; un hilo lector drena stdin a una cola mutex/cond
   y un hilo escritor drena la cola de stdout hacia el pipe. `pthread` se usa
   en RPC, en el writer, en jobs asíncronos de tools y en fixtures de test. La
   cola de stdout está acotada a 16 MiB para evitar crecimiento sin límite.
3. **libcurl** es la única dependencia dinámica obligatoria.
4. **yyjson** se usa para lectura/escritura hasta M4.
5. **`tau_json` requiere `tau_json_init`** (o `= {0}`) antes del primer uso.
6. **Linux primero**, macOS compila y pasa la suite en CI. Windows en M9.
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
12. [x] Implementar `--print`; `--mode json` queda para M4.
13. [x] Implementar retries/backoff y fixtures de wire.
14. [x] Correr las cuatro configuraciones de build.
15. [x] Actualizar `docs/PORT-PLAN.md` (M2 completado), `README.md` y
    `RESUMEN-4.md`.
16. [x] Implementar tipos, loop y estado de M3.
17. [x] Implementar colas, hooks, abort y `continue` con drenaje de colas.
18. [x] Agregar `test/test_agent.c` y correr las cuatro configuraciones.
19. [x] Actualizar `docs/PORT-PLAN.md` (M3 primera pasada), `README.md` y
    `RESUMEN-5.md`.
20. [x] Implementar scheduling paralelo (event order de `pi`) y hooks
    `prepare_request`/`prepare_next_turn` (mensajes, modelo/thinking, tools y
    contexto).
21. [x] Cerrar M3 documentando el overlap real de tools como divergencia de la
    API síncrona.
22. [x] Actualizar `docs/PORT-PLAN.md` (M3 cerrado), `README.md` y
    `RESUMEN-7.md`.
23. [x] Iniciar M4: `--mode json`, sesiones y coding tools.
24. [x] Implementar las siete tools integradas con tests y cuatro
    configuraciones.
25. [x] Implementar el núcleo de sesiones JSONL v3 y `--mode json`.
26. [x] Implementar branching y fork de sesiones.
27. [x] Implementar migración v1/v2.
28. [x] Implementar descubrimiento de directorio, nombres y búsqueda de sesiones.
29. [x] Integrar `--session-dir`, `-c`, `--session-id` y `--fork` en la CLI.
30. [x] Implementar settings/`AGENTS.md`.
31. [x] Implementar `createBranchedSession`/clone.
32. [x] Implementar compactación automática.
33. [x] Implementar `--tools`, `--exclude-tools` y `--no-tools`.
34. [x] Unificar `--print` con el agent loop y soportar flags de sesión.
35. [x] Implementar prompt templates y expansión `/name`.
36. [x] Implementar skills, sección del system prompt y `/skill:name`.
37. [x] Implementar compactación manual (`--compact [instructions]`) y
    eventos JSON.
38. [x] Actualizar `docs/PORT-PLAN.md`, `README.md` y `RESUMEN-22.md`.
39. [x] Implementar la primera rebanada de RPC JSONL (`RESUMEN-23.md`).
40. [x] Implementar model switching y thinking levels en RPC (`RESUMEN-24.md`).
41. [x] Implementar comandos de sesión y nombres en RPC (`RESUMEN-25.md`).
42. [x] Correr la matriz completa de cinco builds y publicar
    `cf2c608 feat: add RPC session switching`.
43. [x] Documentar estado, verificación y pendientes en `RESUMEN-26.md`.
44. [x] Implementar RPC `bash` y decidir el tratamiento de `bashExecution`
    (implementado sin registro; ver `RESUMEN-27.md`).
45. [x] Implementar RPC `export_html` (transcript estático; ver `RESUMEN-28.md`).
46. [x] Extraer la API C estable en `include/tau/` y un consumidor de prueba
    (ver `RESUMEN-29.md`).
47. [x] Emitir la respuesta de `prompt` en preflight y cerrar el bucle RPC
    ordenadamente ante SIGINT/SIGTERM/SIGHUP (ver `RESUMEN-30.md`).
48. [x] Añadir concurrencia real RPC durante un prompt (`RESUMEN-35.md`).
49. [x] Añadir un cliente RPC externo (`test/rpc_client.py`) y registrarlo como
    test opcional `cli_rpc_python` (ver `RESUMEN-31.md`).
50. [x] Verificar macOS: compilación y suite completa en CI (ver `RESUMEN-32.md` y `RESUMEN-35.md`).
51. [x] Encolar `steer`/`follow_up` en idle, emitir `queue_update` y devolver
    `clear_queue` (ver `RESUMEN-33.md`).
52. [x] Documentar y probar el backpressure de stdout; stdin se drena en un
    hilo lector y stdout en un hilo escritor con cola acotada (ver
    `RESUMEN-34.md`, `RESUMEN-35.md` y `RESUMEN-44.md`).
53. [x] Paridad de `bashExecution`/`bash_execution_update`/abort y proyección
    de contexto (ver `RESUMEN-36.md`).
54. [x] Paridad opcional de HTML (template, temas, Markdown, metadatos,
    renderers de tools y `bashExecution`; ver `RESUMEN-37.md`).
55. [x] Documentar el cierre de M5 y la verificación de la matriz en
    `RESUMEN-37.md`.
56. [x] Integrar `custom_message`/`branch_summary` en la proyección de
    contexto, `get_messages`, `messageCount` y HTML (ver `RESUMEN-39.md`).
57. [x] Ampliar la API C con steering/follow-up, `clear_queues` y vista tipada
    de mensajes (ver `RESUMEN-40.md`).
58. [x] Aceptar imágenes base64 en `prompt`/`steer`/`follow_up` y conservarlas
    en colas, sesión y `get_messages` (ver `RESUMEN-41.md`).
59. [x] Normalizar/redimensionar imágenes según límites de modelo y exponerlas
    en la API C (ver `RESUMEN-42.md`).
60. [x] Añadir adjuntos `@file` de texto/imágenes a `--print`/`--mode json` y
    detección de MIME por bytes (ver `RESUMEN-43.md`).
61. [x] Añadir providers personalizados a la API C con respuesta completa,
    tool calls, usage y errores (ver `RESUMEN-43.md`).
62. [x] Probar el `RpcClient` real de pi contra `tau` con un shim stdio (ver
    `RESUMEN-43.md`).
63. [x] Publicar `3a62d7a` y verificar la suite completa en CI macOS clang.
64. [x] Añadir streaming opcional de texto a los providers personalizados de la
    API C (`emit_text`/`emit_ctx`).
65. [x] Añadir un writer de stdout no bloqueante con cola acotada, hilo
    dedicado y callback de fallo para CLI y RPC (ver `RESUMEN-44.md`).
66. [x] Implementar la API asíncrona de tools con overlap real, cancelación
    cooperativa y tests de concurrencia (ver `TODO.md`).
67. [x] Host de extensiones C/Lua: ABI versionada, Lua 5.4 opcional,
    `--extension` y tools de extensión (ver `RESUMEN-46.md`).
68. [x] Exponer `extension_ui_*` en el host C/Lua, con backend RPC y
    cancelación por abort/EOF/timeout (ver `RESUMEN-47.md`).
69. [x] Comandos de extensión C/Lua, `/<name>` en CLI/RPC, `get_commands`,
    disposiciones `handled`/`started` y UI/abort de comandos (ver
    `RESUMEN-48.md`).
70. [x] Aislamiento de Lua: cuotas de memoria/instrucciones, sandbox reforzado
    y tests de carga/callback (ver `RESUMEN-49.md`).
71. [x] MCP non-interactive: stdio/HTTP streamable, tools, resources,
    configuración y tests offline (ver `RESUMEN-50.md`).
72. [ ] Retomar M6 (TUI) después de validar el cierre non-interactive.
73. [x] Implementar `openai-responses` (M7a): request/input tipado, streaming
    de texto/reasoning/tools, usage, reintentos, cancelación y tests
    (ver `RESUMEN-51.md`).
74. [x] Endpoints y modelos custom vía `models.json` compatible con pi:
    `providers`, `baseUrl`/`api`, `models[]`, límites, trust y keyless
    (ver `RESUMEN-54.md`). `--api`/`--provider` ad-hoc quedan opcionales.
75. [ ] Azure OpenAI: `api-key`, `api-version` y URL de deployment.
76. [x] Replay de razonamiento en `openai-responses`: ids `call_id|fc_id`,
    firma con `encrypted_content`, `include`, backfill y pareo seguro
    (ver `RESUMEN-52.md`).
77. [x] Búsqueda difusa en `tau models list [query]` y `query` en
    `get_available_models`; la lista de modelos custom queda ligada al ítem 74
    (ver `RESUMEN-52.md`).
78. [x] Auditoría OpenAI/Anthropic: replay de thinking Anthropic y
    redacted, concatenación de firmas, backfill múltiple de Responses, mínimo
    de `max_output_tokens`, pareo de tool results al abortar y omisión de
    turnos abortados (ver `RESUMEN-53.md`).
79. [ ] Confirmar la CI de `d41a94a`, `bdda536`, `2e39987` y `3df5979`.
80. [x] Ollama/llama.cpp de primera clase: keyless, configuración persistente
    de `baseUrl`/modelos, listado, límites y tests (ver `RESUMEN-54.md`).
81. [ ] Paridad Anthropic para proxies (`cache_control`, beta headers,
    `stop_sequences`, interleaved thinking).
82. [ ] Test end-to-end de un tool call de `openai-responses` a través del
    agente, la sesión y el segundo turno; compatibilidad local de
    `stream_options` y firma Anthropic.
83. [ ] Pulido local opcional: `GET /v1/models`, smoke con binarios reales,
    `providers.<built-in>.baseUrl` y keyless en la API C.
