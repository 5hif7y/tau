# Plan de port: pi (TypeScript) a tau (C99)

Fecha: 2026-11-04
Referencia: `pi` en `42cb822f1` (`earendil-works/pi`)
Estado: M2, M3, M4 y M5 completados para el alcance inicial non-interactive
(2026-10-29); M8 está cerrado para ese alcance con host C/Lua, UI, comandos,
aislamiento de Lua y MCP stdio/HTTP. Quedan follow-ups opcionales (TUI,
plataformas y auth ampliado). El bucle RPC JSONL cubre
prompt/eventos (incluidas imágenes base64 normalizadas a los límites del
modelo), inspección de sesión, stats,
compactación, model switching, creación/cambio/fork/clone y nombres de sesión,
thinking levels, modos de cola, descubrimiento de comandos, `bash` y
`export_html`. La API C estable está
disponible en `include/tau/` con instalación/export, providers personalizados,
la respuesta de `prompt` se emite en preflight, el cierre por señales está
implementado, hay un cliente RPC externo en Python, un cliente TypeScript de
pi con shim stdio, un lector de stdin que permite controles durante un prompt y
un writer de stdout con cola acotada.
La CLI `--print`/`--mode json` acepta adjuntos `@file` de texto e imágenes con
sniffing de MIME. La paridad de `bash` está cerrada (registro, streaming y abort
real) y la paridad HTML también (template autocontenido, temas, Markdown,
metadatos y renderers). Linux y macOS compilan y pasan la suite en CI para
`6a30ac8`, incluida la rebanada de MCP, en los seis jobs (83 tests en Linux con
Node; 82 en macOS sin `cli_rpc_pi_client`). La lista transparente de pendientes
está en `TODO.md`. El writer de stdout usa una cola acotada de
16 MiB con un hilo dedicado. El cliente MCP non-interactive soporta stdio y
HTTP streamable, tools `direct`/`hidden`, resources y configuración
global/proyecto compatible con pi, sin OAuth ni codemode. M4
(coding core) está cerrado con `read`, `write`, `edit`,
`ls`, `find`, `grep`, `bash`, el núcleo de sesiones JSONL v3 (con
branching/fork/clone, descubrimiento de directorio, flags de sesión y migración
v1/v2), filtrado de tools, settings por capas, contexto
`AGENTS.md`/`CLAUDE.md`, system prompt, compactación automática y manual,
skills, prompt templates y `--print`/`--mode json` sobre el mismo agent loop.
M1 completado, adaptadores Anthropic/OpenAI, vtable/registro de proveedores,
auth `0600`, `--print`, retries/backoff y fixtures de wire listos.
M3 agrega `Agent`, loop, tools secuenciales/paralelas, colas steering/follow-up,
hooks y eventos. La única divergencia aceptada es que los callbacks C de tools
son síncronos y no se solapan. M4 agrega header/entradas JSONL v3, árbol
append-only, branching/fork/clone, descubrimiento de directorio, flags de
sesión, migración v1/v2, filtrado de tools, settings, contexto de proyecto,
system prompt, compactación automática y manual, skills, prompt templates y
`--print` con tools/sesiones, round-trip de mensajes y eventos JSON.

Alcance inicial (decidido 2026-10-23): **non-interactive**. El primer
entregable cubre `--print`, `--mode json`, RPC y la API C embebida (M0-M5). La
TUI interactiva (M6) y los proveedores auxiliares quedan diferidos hasta que el
núcleo non-interactive tenga paridad verificada.

## 1. Objetivo y criterios de éxito

Construir `tau`, un binario nativo escrito en C99 que reproduzca el
comportamiento observable de `pi`:

1. Ejecuta el mismo agente (loop, herramientas, sesiones, compactación).
2. Lee y escribe sesiones JSONL v3 compatibles con `pi`.
3. Implementa el protocolo RPC JSONL de `pi` y el stream de eventos de
   `--mode json`.
4. Acepta la misma configuración de proyecto y usuario (`.pi/`, `~/.pi/agent/`).
5. Habla los mismos protocolos de proveedor (Anthropic, OpenAI, Google, etc.).

Criterio de éxito del MVP: un cliente RPC existente de `pi` puede apuntar a
`tau` y completar una sesión de coding (prompt, tool calls, streaming,
persistencia, resume) sin cambios en el cliente.

Criterio de éxito de paridad completa: la suite diferencial descrita en la
sección 9 pasa para todos los flujos cubiertos, salvo diferencias declaradas.

## 2. Punto de partida (medido)

`pi` es un monorepo TypeScript con 11 paquetes de runtime:

| Paquete | Líneas `src` | Archivos `src` | Rol |
|---|---:|---:|---|
| `coding-agent` | 76.292 | 254 | CLI, sesiones, tools, extensiones, UI |
| `ai` | 27.951 | 202 | Proveedores LLM, modelos, auth, streaming |
| `durable` | 27.009 | 84 | Runtime durable de conversaciones/tareas |
| `tui` | 19.644 | 46 | Terminal, renderer diferencial, componentes |
| `chord` | 14.902 | 40 | Host de plugins, estado replicado, RPC |
| `mcp` | 3.277 | 18 | Cliente MCP |
| `codemode` | 3.037 | 17 | Sandbox QuickJS/WASI |
| `agent` | 2.539 | 6 | Loop del agente |
| `env` | 2.346 | 8 | Entorno de ejecución |
| `telemetry` | 1.572 | 8 | Contratos de telemetría |
| `evals` | 1.446 | 5 | Evaluaciones |

Total `src`: 180.015 líneas. Incluyendo tests y scripts: 340.811 líneas
TypeScript en 1.623 archivos, 695 archivos de test.

Superficie funcional relevante:

- 52 archivos de proveedor (incluye módulos compartidos) y 10 APIs de
  streaming conocidas.
- 33 comandos RPC y 22 tipos de evento de sesión en `json.md`.
- Formato de sesión JSONL v3 con árbol `id`/`parentId`, migración v1/v2.
- 7 herramientas integradas: `read`, `write`, `edit`, `bash`, `ls`, `grep`, `find`.
- Extensiones TypeScript cargadas con `jiti`, más MCP y codemode.

El puerto completo no es una reescritura lineal: `durable`, `chord`, `codemode`,
`telemetry` y `evals` son proyectos independientes dentro del monorepo. El plan
los separa para que el núcleo sea entregable.

## 3. Definición de C99 en tau

Target: **C99 + POSIX.1-2008**, compilado con:

```sh
cc -std=c99 -D_POSIX_C_SOURCE=200809L -pedantic -Wall -Wextra -Werror
```

Consecuencias:

- C99 puro no tiene hilos, sockets, `poll`, `fork` ni `dlopen`. Esas APIs vienen
  de POSIX y se aíslan en `src/platform/posix/`.
- Sin genéricos, excepciones, `async/await` ni GC. Se usan uniones etiquetadas,
  vtables explícitas, arena/allocators y máquinas de estado.
- Sin `//` prohibido: C99 sí admite `//`. Se admite C99 completo, incluyendo
  declaraciones mezcladas, `stdint.h`, `stdbool.h` y `snprintf`.
- Windows queda fuera del target inicial. La capa `platform` existe desde M0
  para no bloquear un port posterior a Win32.

Windows no es un objetivo de M0-M6. Si se necesita antes, se implementa
`src/platform/win32/` con `IOCP`/`WSA` y se mantiene el resto del código igual.

## 4. Compatibilidad observable

Se considera contrato público, y por tanto se replica:

1. **Sesiones**: JSONL v3, header, entradas `message`, `model_change`,
   `thinking_level_change`, `usage`, `compaction`, `branch_summary`, etc.
   Migración de v1/v2 al cargar. Estructura de árbol y ramas.
2. **RPC**: framing JSONL estricto por LF, `id` de correlación, 33 comandos,
   respuestas y eventos de la sección 9. Errores con `success:false`.
3. **JSON mode**: header de sesión primero, luego los mismos eventos.
4. **CLI**: flags de `docs/cli.md` (`--print`, `--mode`, `--model`, `--provider`,
   `--session*`, `--tools`, `--no-session`, etc.). `--help` no necesita ser
   idéntico byte a byte, pero sí el comportamiento.
5. **Configuración**: `~/.pi/agent/settings.json`, `.pi/settings.json`,
   `AGENTS.md`/`CLAUDE.md`, skills, prompt templates, temas, `mcp.json`.
6. **Wire de proveedores**: request/response equivalentes; los eventos
   `AssistantMessageEvent` deben conservar tipo, orden y contenido.
7. **Archivos en disco**: sesiones, auth, caché de modelos. Los nombres y
   formatos no cambian.

No se considera contrato:

- La implementación interna de extensiones TS/JS (ver sección 12).
- El bundle de npm, `pi update`, instaladores y binarios standalone de Bun.
- La apariencia exacta del HTML export (el contrato es el contenido y que sea
  autocontenido).
- Mensajes de error internos y logs de diagnóstico.

## 5. Arquitectura

### 5.1 Capas

```
+---------------------------------------------------------------+
| modes: interactive (TUI) | rpc | json | print                  |
+---------------------------------------------------------------+
| coding: sessions, resources, compaction, tools, settings, trust|
+---------------------------------------------------------------+
| agent: loop, tool scheduling, queues, events                   |
+---------------------------------------------------------------+
| ai: models, auth, api adapters, images                        |
+---------------------------------------------------------------+
| core: sched, http, sse, json, utf8, fs, proc, log, errors      |
+---------------------------------------------------------------+
| platform: posix (poll, termios, pthread, fork/exec, signals)   |
+---------------------------------------------------------------+
```

Regla de dependencias: solo hacia abajo. `ai` no conoce `coding`; `coding` no
implementa HTTP; `tui` no conoce sesiones.

### 5.2 Layout del repositorio

```
tau/
  CMakeLists.txt
  Makefile                  # wrapper opcional
  cmake/
  docs/PORT-PLAN.md
  include/tau/              # API pública estable (tau_client)
  src/
    core/
      err.c err.h
      str.c str.h
      buf.c buf.h
      vec.c vec.h
      map.c map.h
      arena.c arena.h
      json.c json.h          # wrapper sobre yyjson
      utf8.c utf8.h
      path.c path.h
      fs.c fs.h
      proc.c proc.h
      time.c time.h
      log.c log.h
      sched.c sched.h        # reactor: poll + timers + fd watchers
      stream.c stream.h      # cola de eventos con backpressure
      http.c http.h          # libcurl multi
      sse.c sse.h
      uuid.c uuid.h
      sha256.c sha256.h      # para PKCE/device code
      base64.c base64.h
    ai/
      types.c types.h
      model.c model.h
      catalog.c catalog.h
      auth.c auth.h
      api/
        anthropic_messages.c
        openai_completions.c
        openai_responses.c
        google_generative.c
        google_vertex.c
        azure_openai_responses.c
        mistral_conversations.c
        bedrock_converse.c
        openai_codex_responses.c   # SSE primero; WS después
      images.c images.h
    agent/
      types.c types.h
      agent.c agent.h
      loop.c loop.h
      internal.h
      tools.c tools.h         # M3/M4: tools integrados
      events.c events.h       # M3/M4: serialización de eventos
    coding/
      messages.c messages.h
      session.c session.h
      session_store.c
      system_prompt.c
      resources.c
      skills.c skills.h
      prompts.c prompts.h
      settings.c
      trust.c trust.h
      compaction.c
      usage.c
      tools/read.c write.c edit.c bash.c ls.c grep.c find.c truncate.c
      tools/diff.c path_utils.c
      modes/print.c
      modes/json.c
      modes/rpc.c
      modes/interactive.c
    tui/
      terminal.c terminal.h
      renderer.c renderer.h
      screen_main.c screen_alt.c
      keys.c
      editor.c
      components/*.c
      markdown.c
      theme.c
      images.c
    ext/
      host.c host.h           # host C/Lua en proceso
    mcp/
      mcp.c mcp.h             # cliente MCP stdio/HTTP
    platform/
      posix/*.c
      win32/*.c               # fase posterior
  test/
    unit/
    fixtures/                 # SSE, sesiones, terminal
    differential/             # harness pi vs tau
  third_party/
```

### 5.3 Modelo de ejecución

No hay `async/await`. Se usa un reactor único con máquinas de estado:

```c
typedef struct tau_sched tau_sched;
typedef struct tau_task  tau_task;

typedef void (*tau_task_step)(tau_task *t, int ready_fd, int events);
typedef void (*tau_task_done)(tau_task *t, tau_err *err, void *result);

void tau_sched_post(tau_sched *s, tau_task *t);
void tau_sched_cancel(tau_sched *s, tau_task *t);
int  tau_sched_run(tau_sched *s);   /* corre hasta que no queden tareas */
```

- **HTTP**: `libcurl` en modo `CURLM` (multi). Cada request es una tarea que
  avanza con `curl_multi_poll` y alimenta el parser SSE incremental.
- **SSE**: parser que acepta chunks arbitrarios, CRLF, comentarios, `event:`,
  `data:` multilínea y EOF sin línea final. Emite eventos tipados.
- **Streams**: `tau_stream` es una cola acotada de eventos con un callback de
  consumo. Si el consumidor no drena, el productor se suspende; nunca se
  bloquea el reactor ni se pierde un evento.
- **Herramientas**: `fork`/`exec` + pipes integrados como fds del reactor.
  `bash` usa `/bin/bash -lc` (o el shell configurado en Windows).
- **Trabajo CPU** (resize de imágenes, diff grande, highlight): pool de
  `pthread` acotado, con `tau_sched_post` al terminar. POSIX threads, no C99.
- **Cancelación**: `tau_ai_request.should_abort` es un callback cooperativo con
  contexto; los adaptadores lo consultan antes y después de cada evento SSE,
  abortan `curl_multi`, cierran SSE y emiten un error `canceled` una sola vez.
  El loop del agente lo conecta a `tau_agent_abort` y marca el mensaje con
  `stopReason: "aborted"`. Los jobs asíncronos consultan el abort de forma
  cooperativa y pueden cancelarse con el callback opcional `cancel`.

Orden de eventos: el loop del agente es el único que decide el orden. Los
adaptadores de proveedor solo emiten eventos `AssistantMessageEvent`; el loop
los reenvía y agrega `message_*`, `turn_*`, `agent_*`. Esto replica el diseño
de `packages/agent/src/agent-loop.ts` y evita que cada modo reordene eventos.

### 5.4 Memoria y errores

- `arena` por request y por turno; todo lo que vive dentro de un request se
  libera de una vez. Objetos que cruzan turnos usan allocator explícito.
- Sin ownership implícito: cada función documenta quién libera. `tau_str` y
  `tau_buf` son dueños de su buffer; las vistas son `(ptr,len)` sin ownership.
- Errores como valor:

```c
typedef struct {
    int         code;        /* TAU_OK, TAU_EIO, TAU_EJSON, TAU_EPROVIDER, ... */
    const char *domain;
    char        message[512];
} tau_err;

int tau_http_get(..., tau_err *err);
```

- Un fallo de proveedor nunca hace `abort()` ni sale del proceso: se convierte
  en un `AssistantMessage` con `stopReason: "error"` y `errorMessage`, igual
  que el contrato de `StreamFn` de `pi`.
- `SIGPIPE` se ignora; errores de escritura se propagan.

### 5.5 JSON

`yyjson` (MIT, vendorizado) para lectura. Para escritura, M0-M3 usa el writer
de `yyjson`; el writer propio llega en M4, porque el orden de campos y la
omisión de `undefined` son observables en los fixtures de sesión. Reglas:

- Números: preservar enteros como `int64`; floats con `%.17g` solo cuando el
  origen es float. `pi` usa `JSON.stringify`, que produce el mínimo de dígitos;
  el writer debe igualar eso para los campos de sesión.
- Strings: escapar `"` `\` y controles; UTF-8 válido se emite tal cual.
- Sin `any`: las estructuras son uniones etiquetadas + tabla de campos.

## 6. Mapa de módulos

### 6.1 Núcleo obligatorio (MVP)

| pi | tau | Notas |
|---|---|---|
| `ai/src/types.ts` (915) | `ai/types.*` | Mensajes, contenido, usage, stop reasons |
| `ai/src/models.ts` + `providers/*.models.ts` | `ai/model.*`, `ai/catalog.*` | Catálogo embebido + refresh remoto |
| `ai/src/api/anthropic-messages.ts` (1.705) | `ai/api/anthropic_messages.c` | SSE, thinking, tools, cache |
| `ai/src/api/openai-completions.ts` (1.754) | `ai/api/openai_completions.c` | Chat Completions compatible |
| `ai/src/utils/event-stream.ts` | `core/stream.*` | Cola async con backpressure |
| `ai/src/utils/retry.ts` | `core/retry.*` | Reintentos y clasificación de errores |
| `agent/src/agent-loop.ts` (959) | `agent/loop.c` | Steering, follow-up, tool modes |
| `agent/src/agent.ts` (623) | `agent/agent.c` | Estado y API |
| `coding-agent/src/core/session-manager.ts` | `coding/session.c` | JSONL v3, árbol, ramas, fork/clone, storage |
| `coding-agent/src/core/messages.ts` | `coding/messages.c` | `AgentMessage` -> `Message` |
| `coding-agent/src/core/system-prompt.ts` | `coding/system_prompt.c` | Secciones y parches |
| `coding-agent/src/core/resource-loader.ts` | `coding/resources.c` | AGENTS/CLAUDE, settings, system prompt |
| `coding-agent/src/core/skills.ts` | `coding/skills.c` | Descubrimiento y expansión de skills |
| `coding-agent/src/core/prompt-templates.ts` | `coding/prompts.c` | Prompt templates |
| `coding-agent/src/core/tools/*` | `coding/tools/*` | 7 tools + truncado + diff |
| `coding-agent/src/core/compaction/*` | `coding/compaction.c` | Resumen y umbrales |
| `coding-agent/src/modes/print-mode.ts` | `coding/modes/print.c` | `--print` |
| `coding-agent/src/modes/json-event.ts` | `coding/modes/json.c` | `--mode json` |
| `coding-agent/src/modes/rpc/*` | `coding/modes/rpc.c` | JSONL bidireccional |
| `tui/src/*` | `tui/*` | Fase M6 |

### 6.2 Proveedores por fases

| Fase | APIs |
|---|---|
| M2 | `anthropic-messages`, `openai-completions` |
| M7a | `openai-responses`, `azure-openai-responses`, `google-generative-ai`, `google-vertex`, `mistral-conversations` |
| M7b | `bedrock-converse-stream` (SigV4), `openai-codex-responses` (SSE y WS), `pi-messages` |
| M7c | Clasificadores (`system-one`, `llama-cpp-classify`, `openai-decisions`) |

Cada proveedor se implementa contra fixtures de SSE grabados. Un proveedor sin
fixture no se marca como terminado.

Prioridad confirmada (2026-11-04): DeepSeek (completo) y Ollama/llama.cpp
(primera clase vía `models.json` y keyless, `RESUMEN-54.md`).
`openai-responses` y Anthropic Messages siguen soportados. Azure,
OpenRouter/Groq/Together/Fireworks, las fases M7b/M7c y Google/Vertex/Mistral
nativo quedan como base documentada en `TODO.md`, sin implementación prevista.

### 6.3 Auxiliares

| Paquete | Decisión |
|---|---|
| `telemetry` | Puerto mínimo: spans y no-op adapter. Sin exportadores en MVP. |
| `mcp` | M8 completado: cliente stdio + HTTP streamable, tools y resources. |
| `codemode` | Fuera de alcance; si se añade, sandbox Lua sin QuickJS/JavaScript. |
| `chord` | Fuera de alcance; su RPC se solapa con el de `coding-agent`. |
| `durable` | Fuera de alcance; solo si se implementa el modo servidor. |
| `env` | Fuera de alcance; el sandbox de tools es del sistema operativo. |
| `evals` | Fuera de alcance; se reemplaza por tests diferenciales. |

## 7. Dependencias

Política: mínimo de dependencias de sistema; lo demás vendorizado y fijado.

| Necesidad | Elección | Modo |
|---|---|---|
| HTTP/TLS/proxy | `libcurl` | Sistema (versión mínima 8.x) |
| JSON | `yyjson` | Vendorizado |
| Unicode | `utf8proc` | Vendorizado |
| SQLite (sesiones/telemetría opcional) | `sqlite3` amalgamation | Vendorizado (M8+) |
| Imágenes (decode/resize/encode) | `stb_image`, `stb_image_resize2`, `stb_image_write` | Vendorizado |
| Markdown | parser propio mínimo o `md4c` | Vendorizado (M6) |
| YAML frontmatter | subconjunto propio | Propio |
| Glob/ignore | implementación propia | Propio |
| Diff | Myers propio (port de `edit-diff.ts`) | Propio |
| Threads/red/terminal | POSIX | Sistema |
| Tests | `test.h` propio + CTest | Propio |
| Cliente RPC externo (opcional) | Python 3 | Sistema (sólo test) |
| Interop con `RpcClient` de pi (opcional) | Node >=22 + fuente de pi | Sistema (sólo test) |

No se usa `libuv`, `glib`, `json-c` ni C++ en runtime. `libcurl` es la única
dependencia dinámica obligatoria.

## 8. Hitos

Estimaciones gruesas para un desarrollador senior, sin contar revisión externa.
El orden es deliberado: primero el contrato del agente, después la UI.

### M0 - Esqueleto y CI (1-2 semanas) - COMPLETADO 2026-10-23

Entregables:

- CMake + `-std=c99 -pedantic -Werror`, build debug/release.
- `tau --version`, `tau --help` mínimo.
- `tau_err`, `tau_str`, `tau_buf`, `vec`, `map`, `arena`, `log`.
- `yyjson` vendorizado + tests de roundtrip.
- CTest, ASan/UBSan, CI Linux (gcc y clang).
- `AGENTS.md` del repo con reglas de estilo y verificación.

Aceptación: build limpio en gcc/clang, tests unitarios verdes, sin warnings.

### M1 - Runtime de I/O (2-3 semanas) - COMPLETADO 2026-10-23

Entregables:

- Reactor `poll` + timers + watchers de fd.
- `tau_stream` con backpressure y cancelación.
- HTTP sobre `libcurl` multi: GET/POST, headers, proxy, timeouts, streaming.
- Parser SSE incremental con tests de chunking arbitrario.
- `uuid`, `base64`, `sha256`, `utf8`, path y fs básicos.
- Servidor HTTP local de test para fixtures.

Implementado:

- `src/core/sched.[ch]`: reactor `poll` con min-heap de timers, watchers de fd,
  cola de `post`, cancelación de timers y `tau_sched_stop`. El timeout de
  `poll` se calcula desde el próximo timer; sin busy-wait.
- `src/core/stream.[ch]`: FIFO circular acotada de `void *`, `TAU_ERR_AGAIN`
  cuando está llena, cierre, drenaje y callback de destrucción.
- `src/core/http.[ch]`: `libcurl` multi integrado con sockets/timers del
  reactor; GET/POST, headers, body, proxy, user-agent, redirects, timeouts,
  streaming de headers/body, cancelación y mapeo de errores.
- `src/core/sse.[ch]`: parser incremental con CRLF/LF, comentarios,
  `event`/`data` multilínea/`id`/`retry`, límites de línea y evento, y flush
  de un evento pendiente en EOF.
- `src/core/{base64,sha256,uuid}.[ch]` y
  `src/platform/{random.h,posix/random.c}`: base64 con padding/whitespace,
  SHA-256 incremental, UUID v4 desde `/dev/urandom` (sin fallback débil).
- `test/support/test_server.[ch]`: servidor HTTP local en `127.0.0.1` con
  puerto efímero, respuestas normales/chunked, delays y captura de request.

Verificación:

- 22 tests CTest verdes en el hito M1 en Debug GCC, Release GCC, Debug Clang
  y ASan/UBSan+LSan.
- `test_http`: GET, POST, headers, chunked, status 500, timeout, conexión
  rechazada, cancelación por timer y cancelación a mitad de body.
- `test_sse`: split byte a byte, CRLF, comentarios, `retry`, EOF y límites.
- `test_sched`: orden/cancelación de timers, fd, posts y stop.
- `libcurl` es obligatorio (`find_package(CURL REQUIRED)`); CI instala
  `libcurl4-openssl-dev` en Ubuntu y `curl` de Homebrew en macOS.

Aceptación: fixtures SSE equivalentes parseados con división arbitraria;
cancelación a mitad de stream sin leaks bajo LSan; reactor bloqueado en
`poll` cuando no hay trabajo listo; las cuatro configuraciones en verde.

### M2 - pi-ai fase 1 (4-6 semanas)

Entregables:

- Tipos de mensaje, contenido, usage, stop reasons.
- Catálogo de modelos embebido + parser del catálogo remoto.
- Adaptadores `anthropic-messages` y `openai-completions`: streaming, tools,
  thinking, cache control, imágenes, errores y reintentos.
- Auth por API key y variables de entorno; storage `0600`.
- `tau models list`, resolución `provider/id:thinking`.
- `tau --print` contra un proveedor real.

Progreso 2026-10-23:

- `src/ai/types.[ch]`: roles, contenido (texto, thinking, imagen, tool call,
  tool result), usage, stop reasons, mensajes y eventos normalizados; helpers
  de ownership y nombres compatibles (`toolResult`, `toolUse`, etc.).
- `src/ai/model.[ch]`: parser `provider/id[:thinking]`, niveles de thinking y
  catálogo embebido (Anthropic/OpenAI/DeepSeek) con `tau models list`.
- `src/ai/auth.[ch]`: precedencia clave explícita > `~/.pi/agent/auth.json` >
  variable de entorno; lectura y escritura del archivo con directorio `0700` y
  archivo `0600`, mapeo para Anthropic, OpenAI y proveedores comunes. Sin
  loguear secretos.
- `src/ai/faux.[ch]`: proveedor determinista con eventos start/text/tool/done
  y modo error, para tests del agente sin red.
- `src/ai/anthropic.[ch]`: adaptador `anthropic-messages` síncrono con
  `tau_sched`/`tau_http`/`tau_sse`: texto, thinking, tool calls, usage, stop
  reasons, imágenes/tool results de request y errores HTTP.
- `src/ai/openai.[ch]`: adaptador `openai-completions` síncrono con
  `tau_sched`/`tau_http`/`tau_sse`: texto, reasoning, tool calls, usage,
  imágenes/tool results de request y errores HTTP.
- `src/ai/provider.[ch]`: vtable con `stream(state, request, base_url, cb, ctx,
  err)` y registro por API (`anthropic-messages`, `openai-completions`);
  `tau_ai_provider_faux` construye el proveedor determinista.
- `src/ai/auth.[ch]`: storage en `~/.pi/agent/auth.json`; lectura y escritura
  por proveedor, y helpers de filesystem con modos privados.
- `src/cli/main.c`: `--print` con `--model`, `--system`, `--max-tokens`,
  `--api-key`, `--base-url` y `--faux-text`; salida de texto final, errores a
  stderr y códigos 2 (uso) / 1 (proveedor/config).
- Thinking request-side: Anthropic `budget_tokens` por nivel y OpenAI
  `reasoning_effort` con `xhigh`/`max` mapeados a `high`.
- `src/ai/retry.[ch]`: política de reintentos a nivel HTTP equivalente a
  `provider-retry.ts`: estados 408/409/429/>=500, override
  `x-should-retry`, `retry-after-ms`, `retry-after`, backoff exponencial
  500ms-8s, cap por defecto de 60s y clasificación de errores de assistant
  para reintentos de agente.
- Retries en Anthropic/OpenAI: solo antes de emitir el primer evento, con
  `max_retries` y `max_retry_delay_ms` en `tau_ai_request` y en las opciones de
  cada adaptador. Un delay pedido por el servidor mayor al cap es terminal.
- `test/support/test_server.[ch]`: secuencias de respuestas y headers
  arbitrarios para probar retries y errores HTTP.
- `test/fixtures/ai/`: fixtures SSE con CRLF, comentarios, `ping`, usage
  separado y `[DONE]` sin línea en blanco final; `test_wire_fixtures` valida
  texto, usage y secuencia de eventos.
- Tests nuevos: `test_retry` y `test_wire_fixtures`, más casos de retry en
  `test_anthropic` y `test_openai`; total 35 CTest al cierre de M2 (36 con
  `test_agent` de M3).
- Auditoría 2026-11-04: Anthropic ahora reenvía `thinking` firmado y
  `redacted_thinking`, concatena `signature_delta` y degrada thinking sin firma
  a texto; `openai-responses` backfillea todos los items de razonamiento,
  conserva deltas sin summary y aplica el mínimo de `max_output_tokens`. Ver
  `RESUMEN-53.md`.

Pendiente M2:

- Ninguno. `--mode json` se traslada a M4.

Aceptación: para cada fixture, la secuencia de `AssistantMessageEvent` coincide
con `pi` (tipo, orden, contenido). Reintentos y errores HTTP equivalentes.

### M3 - Agent core (3-4 semanas)

Estado 2026-10-23: M3 cerrado con una divergencia documentada. La suite completa
pasa 37/37 en Debug GCC, Release GCC, Debug Clang y ASan/UBSan+LSan;
`test_agent` ejecuta 373 checks y `test_coding_tools` 217.

Implementado:

- `src/agent/types.[ch]`: mensajes/eventos del agente, tools, resultados,
  hooks, configuración y modos de cola.
- `src/agent/agent.[ch]`: `Agent` opaco con transcript, colas steering/follow-up,
  abort, accessors, helpers de tool result y `continue`.
- `src/agent/loop.[ch]`: `agent_loop`, `agent_loop_continue`, streaming del
  proveedor, tools, colas, hooks y eventos `agent_*`/`turn_*`/`message_*`.
- Modos de cola `one-at-a-time` (default, igual que `pi`) y `all`.
- `tau_agent_continue` drena steering y luego follow-up cuando el último
  mensaje es del asistente; los prompts drenados de steering omiten el poll
  inicial de steering, como `pi`.
- Tools secuenciales: búsqueda por nombre, validación de `required` y tipos de
  primer nivel, `tool_execution_update`, errores y `terminate`.
- Scheduling paralelo: todos los calls se preparan primero, los results
  inmediatos terminan durante la preparación y los preparados terminan antes de
  agregar los mensajes en orden de call. Los callbacks síncronos se ejecutan
  serialmente. Las tools con `start` arrancan jobs asíncronos que pueden
  solaparse; el agente espera sus resultados en orden de call. Una tool con
  `execution_mode` secuencial fuerza todo el batch a modo secuencial, igual que
  `executionMode` de `pi`. El hook `prepare_arguments` normaliza los argumentos
  antes de la validación, como `prepareArguments` de `pi`.
- Hooks `beforeToolCall` (block/terminate y reemplazo de argumentos sin
  revalidar), `afterToolCall` (override),
  `transformContext` (filtra/reordena `request->messages` antes de
  `prepareRequest`), `prepareRequest` (request actual), `prepareNextTurn`
  (mensajes, modelo/thinking/tools y contexto persistentes) y `finishTurn`
  (`default`/`continue`/`end`), incluido en errores de proveedor. No hay
  `convertToLlm` porque el transcript ya usa `tau_ai_message`.
- Abort antes/después de cada tool y al finalizar el stream. La cancelación en
  vuelo es cooperativa: `tau_ai_request.should_abort` se consulta antes y
  después de cada evento SSE; los adaptadores emiten un error `canceled`,
  detienen el scheduler y no reintentan. Los streams custom reciben el mismo
  callback.
- Tool results de texto con `is_error`, `duration_ms` y `details_json`
  retenido en el resultado (no se envía al proveedor). Los tool results también
  aceptan partes ordenadas de texto/imagen: Anthropic las serializa como
  bloques de `content` y OpenAI como partes de `content`.
- `tau_ai_request.tools`: Anthropic serializa `input_schema` y OpenAI
  `function.parameters`; `tau_ai_message_copy` permite retener mensajes fuera
  de los callbacks transitorios.
- Tests de loop con `faux`: texto, tool calls, steering `all`/default,
  follow-up, `continue` con cola, unknown tool, argumentos inválidos,
  `transformContext`, `beforeToolCall`, `afterToolCall`, abort, finish turn,
  stop `length`, terminación total/mixta de tools, orden de `finishTurn` con
  tool results persistidos, steering encolado durante `prepareNextTurn`,
  continuación context-only y tool results con partes de texto/imagen. Los
  tests de los adaptadores verifican la cancelación en vuelo y que no hay
  reintento.

Comportamiento aceptado:

- Los callbacks síncronos (`execute`) se ejecutan uno por uno aunque el batch
  sea paralelo, para conservar el orden de eventos de `pi`.
- La API asíncrona (`start` + `tau_agent_tool_job_complete`) permite overlap
  real. El agente inicia todos los jobs asíncronos, ejecuta los tools síncronos
  mientras avanzan y espera los jobs en orden de llamada. `tau_agent_abort`
  marca los jobs como abortados; el worker puede consultar
  `tau_agent_tool_job_aborted` y el `cancel` opcional se invoca una vez.
- El worker no debe llamar a `tau_agent_tool_update` ni a otros hooks del
  agente desde otro hilo; sólo debe llenar el `tau_agent_tool_result` y llamar
  a `tau_agent_tool_job_complete`.
- El agente bloquea mientras espera el job, así que el worker necesita otro
  hilo/tarea. En embedded single-thread sin event loop separado se usa
  `execute`.
- Al abortar un batch, todos los tool calls restantes reciben un
  `tool_result` con `"Operation aborted"` para no dejar `tool_use` huérfanos.
  Los mensajes assistant con `stop_reason` `error`/`aborted` se omiten al
  construir requests posteriores (quedan en la sesión/HTML).

Aceptación: los tests de `packages/agent/test` relevantes portados y verdes;
orden de eventos idéntico al de `pi` en escenarios con colas, tools paralelas y
abortos. La cobertura local incluye un test de overlap con dos jobs asíncronos
y un test de `start` que completa de forma síncrona.

### M4 - Coding core (5-7 semanas)

Estado: completado (2026-10-28), salvo las divergencias declaradas abajo. Las
siete tools integradas, el núcleo de sesiones JSONL v3 (header, árbol
append-only, mensajes, entradas de setup, `session_info`/nombres,
branching, fork/clone (incluido en memoria), descubrimiento de directorio,
flags de sesión, migración v1/v2, filtrado de
tools, settings por capas, contexto `AGENTS.md`/`CLAUDE.md`, system prompt,
compactación automática y manual, totales de usage/costos, project trust,
skills, prompt templates, adjuntos `@file` de texto/imágenes y `--print` sobre
el agent loop) y `--mode json` están implementados.

Entregables:

- `AgentSession`, `SessionManager`, JSONL v3, ramas, fork/clone, migración.
  (branching/fork, clone, directorio por defecto, flags de CLI y migración
  hechos)
- Contexto: `AGENTS.md`/`CLAUDE.md`, skills, prompt templates, settings,
  project trust. (AGENTS/CLAUDE, settings, system prompt, skills, prompt
  templates y trust hechos)
- Tools `read` (hecho), `write` (hecho), `edit` (hecho), `ls` (hecho),
  `find` (hecho), `grep` (hecho), `bash` (hecho), con truncado, límites de
  bytes/líneas y diff unificado.
- Compactación automática (hecha), manual (hecha), usage/costos (hechos),
  cache stats básicos (incluidos en los totales de usage).
- Modos `text`/`print` y `json` (ambos comparten el agent loop, con
  `--session`, `--no-session`, `-c`, `--session-id`, `--fork`, filtrado de
  tools, skills y prompt templates), más `--compact [instructions]` para
  compactación manual.
- Adjuntos `@file` para el primer prompt de `--print`/`--mode json`: texto
  envuelto en `<file name="ruta-absoluta">...</file>`, imágenes adjuntadas como
  contenido de imagen, archivos vacíos omitidos y archivos inexistentes
  fatales. El MIME se detecta por bytes (PNG/APNG, JPEG/JFIF, GIF, WebP y BMP);
  APNG y JPEG con marcador `0xff 0xf7` se rechazan.

Divergencias de M4:

- El modo non-interactive no muestra el prompt de project trust ni escribe
  `trust.json`: `--approve`/`--no-approve` son overrides por corrida. Sin
  decisión guardada y con `defaultProjectTrust: ask`, el proyecto queda
  untrusted. El store es de sólo lectura y un JSON inválido es fatal.
- Project trust controla `.pi/settings.json`, `.pi/SYSTEM.md`,
  `.pi/APPEND_SYSTEM.md`, `.pi/skills`, `.pi/prompts` y `.pi/mcp.json`.
  `AGENTS.md`/`CLAUDE.md` se cargan siempre, igual que `pi`; las rutas
  explícitas `--skill` y `--prompt-template` también.
- El detector de trust revisa las entradas de `.pi` que `pi` marca como
  trust-requiring (incluidas `mcp.json`, `extensions` y `themes`), pero no
  implementa `.agents/skills` en ancestros.
- Los modificadores de `defaultTools` (`+name`/`-name`) se resuelven contra las
  siete tools integradas, porque `tau` las habilita por defecto. `pi` parte de
  su lista por defecto de cuatro tools.
- Un `settings.json` inválido hace fallar la CLI en vez de emitir un
  diagnóstico y continuar con los valores por defecto.
- La compactación automática corta en el mensaje de usuario más cercano hacia
  atrás; no parte un turno. Se ejecuta antes del prompt y no emite un evento
  JSON propio en `--mode json`; en RPC emite `compaction_start` y
  `compaction_end` con `reason:"threshold"`. La compactación manual se expone
  como `--compact [instructions]` en la CLI, que es una extensión de `tau` (pi
  sólo la ofrece en modo interactivo/RPC); emite `compaction_start` y
  `compaction_end`.
- Para modelos desconocidos o `faux` se asume una ventana de 128000 tokens.
- El frontmatter de prompt templates soporta `description` y `argument-hint`
  como pares `clave: valor`; no se implementa YAML completo. La clave
  `prompts` de settings no está soportada: los templates se descubren en
  `prompts/` global y `.pi/prompts`, o se agregan con `--prompt-template`.
- Los templates se expanden en la CLI mediante `/name args`; no se anuncian
  como comandos interactivos.
- El frontmatter de skills soporta `name`, `description` y
  `disable-model-invocation` como pares `clave: valor`. No se leen
  `.gitignore`/`.ignore`/`.fdignore`, no se emiten diagnósticos de validación
  de nombre/descripción y no se implementa la clave `skills` de settings. Los
  `*.md` directos requieren `description`. Un error de E/S al leer una skill es
  fatal; `pi` emite un diagnóstico y continúa.
- Las skills se expanden en la CLI mediante `/skill:name args`; no se
  anuncian como comandos interactivos.
- Los contadores de tokens de `tau_session_stats_get` saturan en `UINT64_MAX`
  en vez de desbordar. Los totales agregan todas las entradas de la sesión,
  incluidas las compactadas, igual que `pi`.

Aceptación: sesión completa contra el proveedor `faux`; el JSONL emitido es
equivalente al de `pi` tras normalizar IDs y timestamps; `pi` puede abrir una
sesión escrita por `tau` y viceversa; los recursos de proyecto respetan la
decisión de trust.

### M5 - RPC y API C (3-4 semanas)

Estado: completado para el alcance inicial (2026-10-28); quedan follow-ups
opcionales. `--mode rpc` lee comandos JSONL por stdin y escribe
respuestas/eventos por stdout. Comandos soportados:
`prompt`, `abort`, `get_state`, `get_messages`, `get_last_assistant_text`,
`get_session_stats`, `get_entries`, `get_tree`, `get_commands`,
`get_available_models`, `set_model`, `cycle_model`, `new_session`,
`switch_session`, `fork`, `clone`, `get_fork_messages`, `set_session_name`,
`get_available_thinking_levels`, `set_thinking_level`, `cycle_thinking_level`,
`set_steering_mode`, `set_follow_up_mode`, `compact`, `set_auto_compaction`,
`set_auto_retry`, `abort_retry`, `abort_bash`, `clear_queue`, `bash` y
`export_html`. También emite eventos de agente, `agent_settled`,
`thinking_level_changed`, `queue_update` y compactación manual/automática.
`get_entries` acepta
`since`; `compact` acepta `customInstructions`. `set_model`/`cycle_model`
resuelven auth en caliente, persisten `model_change` y ajustan el thinking level
al modelo destino.

Estado actual (2026-11-04): los 76 tests CTest base pasan en Debug GCC,
Release GCC, Debug Clang y GCC/Clang con ASan/UBSan+LSan; con Python 3 y Lua se
agregan `cli_rpc_python`, `cli_rpc_concurrency`, `cli_rpc_bash_abort`,
`cli_rpc_bash_context`, `cli_rpc_extension_ui` y
`cli_rpc_extension_commands`, para 82 tests. Con Node >=22 y la fuente de pi se
agrega `cli_rpc_pi_client`, para 83 tests, incluidos `test_mcp` y `cli_mcp`.
Linux y macOS compilan y pasan la suite en CI para `6a30ac8`, la rebanada de
MCP, en los seis jobs. La compilación con `TAU_WITH_LUA=OFF` se verificó
localmente (80/80). La
superficie inicial de comandos RPC está cubierta, la respuesta de `prompt` se
emite en preflight, el cierre por señales está implementado y la API C está
instalada/exportada. Las imágenes base64 de RPC y de la API C se normalizan a
los límites del modelo (2000x2000, 4.5 MiB de base64, JPEG calidad 80):
PNG/JPEG/GIF/WebP pequeños pasan sin cambios, BMP se convierte a PNG y las
imágenes raster sobredimensionadas se redimensionan/re-codifican. WebP
sobredimensionado se omite con un hint de forma definitiva porque stb no
decodifica WebP para redimensionarlo. La
CLI acepta adjuntos `@file` de texto e imágenes, y la API C acepta providers
personalizados con respuesta completa y streaming opcional de texto. La paridad
de `bash` está cerrada: registra
`bashExecution`, emite `bash_execution_update`, soporta `abort_bash` real y
proyecta el contexto con `excludeFromContext`. La paridad HTML también está
cerrada: template autocontenido, temas claro/oscuro, Markdown server-side,
metadatos, renderers de las siete tools, `bashExecution`, compaction, branch
summary y custom messages. Ver `RESUMEN-27.md` (bash), `RESUMEN-28.md` (export HTML inicial),
`RESUMEN-29.md` (API C embebida), `RESUMEN-30.md` (prompt preflight y señales),
`RESUMEN-31.md` (cliente RPC externo en Python), `RESUMEN-32.md` (macOS y paths
RPC canónicos), `RESUMEN-33.md` (cola idle de steering/follow-up),
`RESUMEN-34.md` (backpressure), `RESUMEN-35.md` (concurrencia de control),
`RESUMEN-36.md` (paridad de bash), `RESUMEN-37.md` (paridad HTML),
`RESUMEN-38.md` (consistencia de `messageCount`), `RESUMEN-39.md`
(`custom_message`/`branch_summary`), `RESUMEN-40.md` (API C con
steering/follow-up y mensajes tipados), `RESUMEN-41.md` (imágenes base64 en
RPC), `RESUMEN-42.md` (normalización/redimensionado de imágenes y API C de
imágenes), `RESUMEN-43.md` (adjuntos `@file`, MIME, providers personalizados e
interop con el cliente de pi), `RESUMEN-44.md` (writer de stdout con cola),
`RESUMEN-45.md` (tools asíncronas y DeepSeek), `RESUMEN-46.md` (host de
extensiones C/Lua), `RESUMEN-47.md` (UI de extensiones C/Lua), `RESUMEN-48.md`
(comandos de extensión C/Lua) y `RESUMEN-49.md` (cuotas y sandbox de Lua).
En idle,
`steer`/`follow_up` responden `disposition:"queued"`, emiten `queue_update` y
se entregan en el siguiente `prompt`; `clear_queue` devuelve y vacía ambas
listas. `prompt`, `steer` y `follow_up` aceptan el array `images` de `pi` con
objetos base64 `{type:"image", data, mimeType}`; las imágenes sobreviven a la
cola, la sesión, `get_messages` y los eventos. Durante un prompt, `steer`,
`follow_up`, `abort`, `clear_queue` y `prompt` con `streamingBehavior` se
procesan en el callback de eventos; el resto se difiere.

Entregables:

- `--mode rpc`: 33 comandos, respuestas, eventos, `extension_ui_*` y comandos
  de extensión para el host C/Lua. (hecho; `bash`, `export_html`, la UI y los
  comandos de extensión cubiertos)
- Comandos RPC `bash` y `export_html`. (hechos)
- Paridad de `bash`: `bashExecution` en sesión y contexto,
  `bash_execution_update`, abort real y buffer rodante. (hecha; ver
  `RESUMEN-36.md`)
- Paridad de `export_html`: template autocontenido, temas claro/oscuro,
  Markdown server-side, metadatos, renderers de tools, `bashExecution`,
  compaction, branch summary y custom messages. (hecha; ver `RESUMEN-37.md` y
  `RESUMEN-39.md`)
- Cola idle de `steer`/`follow_up`, evento `queue_update` y `clear_queue`.
  (hecha)
- Imágenes base64 en `prompt`/`steer`/`follow_up`, normalizadas a los límites
  del modelo, conservadas en colas, sesión, `get_messages` y eventos. (hecha;
  ver `RESUMEN-41.md` y `RESUMEN-42.md`)
- Adjuntos `@file` en `--print`/`--mode json` para texto e imágenes, con
  detección de MIME por bytes y las mismas reglas de normalización. (hecha; ver
  `RESUMEN-43.md`)
- Backpressure en stdout. (hecha: cola acotada de 16 MiB y hilo escritor;
  `fwrite`/`fflush` ocurren fuera del hilo del agente, EPIPE y errores de flush
  se convierten en `TAU_ERR_IO`, y una cola llena devuelve `TAU_ERR_AGAIN`.
  El callback de fallo despierta al bucle RPC; prueba de 300 respuestas y
  cierre de stdout en `RESUMEN-34.md` y `RESUMEN-44.md`. stdin se drena en un
  hilo lector con cola mutex/cond; ver `RESUMEN-35.md`)
- Cierre ordenado por SIGINT/SIGTERM/SIGHUP y respuesta de `prompt` en
  preflight. (hecho)
- API C estable (`include/tau/`) para SDK embebido, con steering/follow-up,
  imágenes en prompt/steer/follow-up, vista tipada de mensajes e imágenes y
  providers personalizados. (hecha; ver `RESUMEN-40.md`, `RESUMEN-42.md` y
  `RESUMEN-43.md`)
- Cliente RPC externo de interoperabilidad. (hecho: `test/rpc_client.py` y test
  opcional `cli_rpc_python` cuando hay Python 3)
- Cliente TypeScript `RpcClient` de pi contra `tau`, con un shim stdio para
  satisfacer el `spawn("node", ...)` de pi. (hecho: `test/rpc_pi_client.mjs` y
  test opcional `cli_rpc_pi_client` con Node >=22 y la fuente de pi; ver
  `RESUMEN-43.md`)
- Concurrencia de control durante un prompt e imágenes en colas vivas. (hecha:
  `steer`, `follow_up`, `abort`, `clear_queue` y `prompt` con
  `streamingBehavior`; prueba `cli_rpc_concurrency` con SSE local pausado; ver
  `RESUMEN-35.md` y `RESUMEN-41.md`)
- Python 3 es una dependencia opcional sólo de test; no se enlaza con `tau` ni
  se instala con la biblioteca.
- Node >=22 y la fuente de `pi` son opcionales sólo para
  `cli_rpc_pi_client`; el test usa un shim stdio y no requiere `node_modules` ni
  `dist` de `pi`.
- Verificación de compilación y suite en macOS. (hecha en CI para `6a30ac8`;
  macOS clang pasa los tests, incluidos el host C/Lua con Lua 5.4, la UI, los
  comandos de extensión, el aislamiento de Lua y MCP. Ver `RESUMEN-32.md`,
  `RESUMEN-35.md`, `RESUMEN-36.md`, `RESUMEN-37.md`, `RESUMEN-43.md`,
  `RESUMEN-44.md`, `RESUMEN-47.md`, `RESUMEN-48.md`, `RESUMEN-49.md` y
  `RESUMEN-50.md`)

API C embebida:

- `include/tau/client.h` y `include/tau/tau.h`: `tau_client` opaco,
  `tau_status`, `tau_error` propiedad del caller, `tau_client_config`,
  `tau_client_event`, callback de eventos JSON, `tau_client_role`,
  `tau_client_message`, `tau_client_image`, `tau_client_image_view`,
  steering/follow-up con imágenes, `clear_queues`, y
  `tau_client_provider_fn`/`tau_client_provider_response` con
  `tau_client_tool_call`.
- `src/api/client.c`: resuelve modelo/auth/base URL, crea el provider (faux,
  wire o callback personalizado), las siete tools, el system prompt y la sesión;
  carga el historial de la rama activa, normaliza imágenes con los límites del
  modelo, ejecuta un prompt síncrono, persiste cada `message_end`, expone el
  último texto, permite abort, encola steering/follow-up con imágenes y
  construye una vista de mensaje con rol, timestamp, número de bloques, número
  de imágenes y texto concatenado. Para un provider personalizado serializa
  `provider`, `model`, `systemPrompt`, `baseUrl`, `apiKey`, `maxTokens`,
  `temperature` opcional, `thinkingLevel`, `messages` y `tools`; adapta texto,
  tool calls, stop reason, usage/costos y errores de la respuesta completa.
  El provider también puede emitir deltas de texto con `emit_text`/`emit_ctx`.
- CMake instala `libtau_core.a`, `libtau_yyjson.a`, `libtau_utf8proc.a`,
  `libtau_stb.a`, `include/tau/` y `tauConfig.cmake`/`tauTargets.cmake`; un
  consumidor externo con `find_package(tau)` compila y ejecuta un prompt faux.
- `test_embedded` usa solo headers públicos y cubre 188 checks: sesión en
  memoria, sesión en archivo, reapertura, eventos JSON, texto final, conteo de
  mensajes, ids/rutas, errores de configuración, steering, follow-up,
  `clear_queues`, vista tipada de mensajes y timestamps, prompt/steer/follow-up
  con imágenes, resize con hint, omisión de WebP sobredimensionado, vistas de
  imágenes top-level y providers personalizados con tool calls, usage y
  errores.

Divergencias de M5:

- Durante un prompt, sólo los controles (`steer`, `follow_up`, `abort`,
  `clear_queue`, `prompt` con `streamingBehavior`) se procesan en el callback
  de eventos. El resto, incluidas lecturas y `prompt` sin `streamingBehavior`,
  se difiere para conservar el orden. `pi` rechaza ese `prompt`; `tau` lo
  difiere (divergencia deliberada). Si el provider aún no envió un evento SSE,
  `abort` espera a ese evento.
- RPC usa un hilo lector de stdin, un hilo escritor de stdout y un hilo
  principal dueño del agente y la sesión. El lector encola líneas en una cola
  mutex/cond; el writer encola bloques de salida en una cola acotada. No hay
  backpressure de entrada; una cola de stdout llena devuelve `TAU_ERR_AGAIN` y
  un stdout cerrado despierta al bucle principal con `TAU_ERR_IO`. Ver
  `RESUMEN-34.md`, `RESUMEN-35.md` y `RESUMEN-44.md`.
- La respuesta de `prompt` se envía en preflight, antes de `agent_start`, y
  `agent_settled` después del run (también si falla o se aborta). Un fallo
  posterior a la respuesta no genera una segunda respuesta de error.
- `SIGINT`/`SIGTERM`/`SIGHUP` se manejan con `sigaction` y un flag
  `sig_atomic_t`; `SIGPIPE` se ignora. Una señal durante un prompt se atiende en
  el callback de eventos y aborta el agente en ese límite.
- `bash` registra entradas `bashExecution` compatibles con `pi`, emite
  `bash_execution_update` con el `id` de la petición y usa un buffer rodante.
  `get_messages` devuelve mensajes con la forma de agente de `pi`, incluidas
  las entradas `bashExecution` excluidas; el contexto del modelo omite las
  excluidas. `abort_bash` mata el grupo de procesos y conserva la salida
  parcial. No hay un evento `bash_execution_end` separado porque `pi` tampoco
  lo emite: la respuesta `bash` contiene el resultado final.
- `get_messages` y `get_state.messageCount` usan la misma proyección:
  `message`, `bashExecution`, `custom`, `branchSummary` y
  `compactionSummary`, tras aplicar `firstKeptEntryId`. Ver `RESUMEN-38.md` y
  `RESUMEN-39.md`.
- `export_html` genera un transcript autocontenido de la rama activa con
  template/JS propio, tema claro/oscuro, Markdown, metadatos de sesión/modelos/
  tools, renderers de las siete tools, `bashExecution`, compaction, branch
  summary y custom messages (texto e imágenes). No reproduce el DOM interactivo
  exacto de `pi` ni los renderers de tools personalizados/extensiones. Las rutas relativas se resuelven contra el
  cwd del proceso; las sesiones en memoria o no escritas se rechazan con los
  mensajes de `pi`.
- `switch_session` rechaza sesiones cuyo cwd guardado difiere del cwd del
  proceso porque el runtime C no rebindea tools ni system prompt; `pi` sí
  reconstruye el runtime para el nuevo cwd.
- Los reemplazos de sesión conservan el modelo y thinking level actuales; no
  restauran el último `model_change`/`thinking_level_change` de la rama.
- No se emiten `session_start`/`session_shutdown` en RPC para
  `new_session`/`switch_session`/`fork`/`clone`; `set_session_name` sí emite
  `session_info_changed`.
- `get_available_models` incluye el modelo actual, los modelos del catálogo con
  credenciales resolubles y `faux`, con costos en cero. `cycle_model` recorre
  ese orden estable; no hay scopes de modelos, así que `isScoped` es `false`.
- `get_commands` usa `scope:"project"`/`origin:"top-level"` para todos los
  recursos.
- `set_auto_retry` sólo guarda el flag; el loop no configura retries.
- `get_state` publica `isStreaming` según el run activo y
  `pendingMessageCount` como la suma de las colas RPC. Las lecturas enviadas
  durante un prompt se difieren, así que el estado en vuelo normalmente no se
  observa desde dentro del run.
- Las entradas idle se transfieren al agente antes de emitir la respuesta de
  `prompt`; si el run falla después, se consideran consumidas. `new_session`,
  `switch_session`, `fork` y `clone` vacían las colas sin emitir
  `queue_update`.
- La API C ejecuta un prompt a la vez y devuelve el texto final del assistant.
  Desde el callback de eventos permite encolar steering/follow-up y limpiar
  colas; `tau_client_message_at` expone una vista tipada de rol, timestamp,
  número de bloques, número de imágenes y texto concatenado (sin argumentos de
  tool calls), y `tau_client_message_image_at` devuelve vistas prestadas de
  imágenes top-level o dentro de tool results. Un provider personalizado se
  registra con `provider_fn`/`provider_ctx` y devuelve una respuesta completa;
  también puede emitir deltas de texto con `emit_text`/`emit_ctx`. No hay
  streaming de tool calls ni de thinking, y el provider sigue emitiendo un único
  `done`. Los eventos se entregan como JSON con los nombres de `pi`.
- `tau_client_new` exige `model`; no hay modelo por defecto. Una sesión
  existente debe tener el mismo cwd que el cliente.
- La API C no carga settings, trust, `AGENTS.md`/`CLAUDE.md`, skills ni prompt
  templates; el consumidor puede pasar `system_prompt`, `tools` y `cwd`. MCP
  sólo se activa con `mcp_config_path` explícito. No persiste entradas
  `model_change`/`thinking_level_change`, aunque sí los mensajes y su usage.
- `tau_client_prompt` trata `stop_reason` `error`, `aborted` y `pending` como
  fallo; `length` se considera una respuesta válida truncada.

Follow-ups opcionales ordenados (detalle operativo en `TODO.md`):

1. Retomar M6 (TUI) después del cierre non-interactive de M8. La
   compatibilidad con extensiones TypeScript queda fuera de alcance.
2. Continuar M7 (providers/auth) y M9 (plataformas/endurecimiento).

La API C ya incluye steering/follow-up, acceso tipado a mensajes e imágenes y
providers personalizados (ver `RESUMEN-40.md`, `RESUMEN-42.md` y
`RESUMEN-43.md`). `branch_summary`/`custom_message` también están integrados en
contexto, `get_messages`, `messageCount` y HTML (ver `RESUMEN-39.md`). Las
imágenes base64 de RPC y de la API C ya se normalizan/redimensionan según los
límites del modelo (ver `RESUMEN-41.md` y `RESUMEN-42.md`). La CLI acepta
adjuntos `@file` de texto e imágenes (ver `RESUMEN-43.md`).

Aceptación: el cliente RPC de `pi` funciona sin cambios; suite de comandos
equivalente; cierre ordenado por EOF y señales (hecho); controles concurrentes
durante un prompt (hecho); paridad de `bash` (hecho); paridad HTML (hecho);
imágenes base64 en `prompt`/`steer`/`follow_up` con normalización por límites
de modelo (hecho); adjuntos `@file` (hecho); providers personalizados en la API
C (hecho); compilación y suite verdes en Linux y macOS (hecho para `6a30ac8`,
incluida la rebanada de MCP).
El cliente Python propio y el cliente TypeScript `RpcClient` de pi
funcionan como pruebas de interoperabilidad (el segundo con shim stdio y Node
>=22). Queda M6.

### M6 - TUI e interactive (8-10 semanas) - DIFERIDO

No forma parte del alcance inicial. Se retoma solo después de M5 y de validar
paridad non-interactive.

Entregables:

- Terminal: raw mode, `termios`, `poll`, resize, bracketed paste, mouse.
- Renderer diferencial main-screen y alt-screen; CSI 2026.
- Componentes: texto, editor, markdown, loader, select, settings, imágenes.
- Keybindings configurables, autocompletado, temas.
- `interactive-mode`: chat, `/` commands, resume/fork, export HTML mínimo.

Aceptación: los escenarios tmux de `.pi/skills/interactive-testing.md` pasan;
snapshots de render diferencial estables en Linux y macOS.

### M7 - Proveedores y auth restantes (4-6 semanas)

Hecho: DeepSeek reutiliza `openai-completions` con `deepseek-flash` (1M de
contexto, visión) y `deepseek-v4-pro` (1M, sin visión), base URL
`https://api.deepseek.com` y `DEEPSEEK_API_KEY`. `openai-responses` está
implementado en `src/ai/openai_responses.c`: `instructions`, `input` tipado,
imágenes, tools, streaming de texto/reasoning/tool calls, usage con cacheados,
stop reasons, reintentos y cancelación; `openai/gpt-5` lo usa. El replay de
razonamiento ya está implementado: ids compuestos `call_id|fc_id`, firma del
item con `encrypted_content`, `include` y backfill desde `response.completed`;
los historiales con ids no pareables degradan sin reenviar razonamiento ni ids.
Ver `RESUMEN-51.md` y `RESUMEN-52.md`.

Ollama y llama.cpp son de primera clase (`src/coding/models_config.c`):
`models.json` compatible con pi (`providers` con `baseUrl`/`api`/`models[]`),
modelos custom en el catálogo/búsqueda, límites por modelo, project trust y
keyless (`authHeader:false` o `--no-auth`). Los providers omiten el header de
auth con clave vacía y `openai-completions` omite `stream_options` en keyless.
Ver `RESUMEN-54.md`.

Pendiente prioritario:

- paridad del API Anthropic que usan los proxies: headers/beta configurables,
  `cache_control`, `stop_sequences` e interleaved thinking;
- pulido local opcional: `GET /v1/models`, smoke con binarios reales,
  `providers.<built-in>.baseUrl` y keyless en la API C;
- riesgos residuales: e2e de `openai-responses` con tool call, compatibilidad
  local de `stream_options` con clave y firma Anthropic.

Futuro documentado, sin implementación prevista (bases en `src/ai/provider.c`,
`src/ai/types.h`, `src/ai/auth.c`, `--base-url`/`--api-key` y
`test/support/test_server.c`): Azure OpenAI, OpenRouter/Groq/Together/
Fireworks, Google Generative AI, Google Vertex, Mistral nativo, Bedrock
Converse con SigV4, `openai-codex-responses` con SSE/WS, OAuth
(PKCE/device/refresh/storage), GitHub Copilot y catálogo remoto. Detalle y
tabla de bases en `TODO.md`.

Aceptación: un fixture por proveedor; smoke manual con credenciales reales
documentado. Sin secretos en logs.

### M8 - Extensiones, MCP y codemode (5-8 semanas)

Decisión confirmada: **Lua 5.4 embebido + ABI C versionada**.

Rebanadas implementadas:

- Host C con `TAU_EXTENSION_ABI_VERSION 1` en `include/tau/extension.h`:
  registro de tools, contexto de ejecución, resultado, `details_json`,
  `terminate` y actualizaciones de progreso.
- Carga de `.so`/`.dylib` con `dlopen` en Linux/macOS y registro estático
  mediante `tau_extension_host_load()` para embedded.
- Host Lua 5.4 opcional (`TAU_WITH_LUA=OFF` mantiene el core sin Lua), scripts
  que devuelven tools y un sandbox que elimina `io`, `os`, `package`, `debug`,
  `coroutine`, `dofile`, `loadfile`, `load` y `require`, elimina
  `string.dump`, redirige `print` a stderr y protege `pcall`/`xpcall` contra
  errores de cuota.
- Cuotas Lua configurables con `tau_extension_host_set_lua_limits()`: allocator
  propio con límite de memoria y presupuesto de instrucciones por carga y por
  callback. Los valores por defecto son 64 MiB y 50 millones de instrucciones;
  las cuotas se aplican también durante la carga del script.
- `--extension <path>` repetible en la CLI; las tools de extensión pasan por
  `--tools`, `--exclude-tools` y `--no-tools`, y no pueden colisionar con las
  built-in.
- UI de extensiones (`TAU_EXTENSION_UI_ABI_VERSION 1`): backend opcional en el
  host, `args.ui` en Lua, `extension_ui_request`/`extension_ui_response` en RPC
  y cancelación
  por abort/EOF/timeout. `--print`/`--mode json` no instalan backend, así que
  los diálogos se cancelan y los setters son no-ops. Ver `RESUMEN-47.md`.
- Comandos de extensión C/Lua (`tau_extension_command`): `/<name> [args]`,
  resultado con `prompt`/`error`, display names duplicados, UI desde comandos,
  `get_commands` con `source:"extension"` y disposiciones
  `handled`/`started` en RPC. Ver `RESUMEN-48.md`.
- Cuotas de memoria/instrucciones y sandbox de Lua, con tests de carga y
  callback. Ver `RESUMEN-49.md`.
- Cliente MCP non-interactive en `src/mcp/mcp.[ch]`: transporte stdio con
  `fork`/`execvp` y HTTP streamable con JSON/SSE, inicialización y paginación,
  tools con nombres `mcp__<server>__<tool>` saneados y sufijo SHA-256 en
  colisiones, `exposure`/`toolExposure` (`hidden` se omite; el resto se expone
  como `direct`), y tools de resources cuando algún servidor anuncia
  `resources`. Ver `RESUMEN-50.md`.
- Configuración `mcpServers` compatible con pi en
  `$TAU_CODING_AGENT_DIR/mcp.json` (o `$PI_CODING_AGENT_DIR`, por defecto
  `~/.pi/agent/mcp.json`) y, sólo con project trust, `<cwd>/.pi/mcp.json`;
  merge superficial global→proyecto y expansión `${ENV}`, `$ENV`, `$$` y
  `!cmd` en `env`/`headers`. No hay OAuth, `tool_search` ni codemode.
- `--no-mcp` y `--no-tools` omiten la carga/conexión; la API C embebida sólo
  opta a MCP mediante `tau_client_config.mcp_config_path` y nunca carga
  settings/trust implícitamente.
- Tests C/Lua, carga real de un módulo compartido, compilación sin Lua, fixture
  MCP stdio local, servidor HTTP local (JSON/SSE/sesión), ejecución de tools
  desde la API C y test CLI de carga/`--no-mcp`/config inválida. Ver
  `RESUMEN-46.md` a `RESUMEN-50.md`.

Pendiente de M8: ninguno para el alcance non-interactive. Un host JSON-RPC
fuera de proceso queda como opción de aislamiento para desktop, no como
requisito del embedded.

LuaJIT se descarta: implementa Lua 5.1, es específico de arquitectura, requiere
memoria ejecutable para el JIT y complica el cross-compile. Si algún día se
necesita rendimiento JIT, se evalúa como backend separado sin cambiar el
contrato C/Lua.

Aceptación non-interactive: una extensión C y una extensión Lua de ejemplo
exponen una tool, un comando y usan la UI; las cuotas y el sandbox de Lua están
cubiertos por tests; MCP stdio/HTTP, tools y resources están cubiertos por
tests offline contra servidores locales. El core compila con Lua desactivado.
La suite de conformidad diferencial completa queda en M9.

### M9 - Plataformas y endurecimiento (3-4 semanas)

- macOS (clang, `kqueue` opcional sobre `poll`).
- Windows: capa Win32, paths, procesos, terminal.
- Fuzzing continuo, ASan/UBSan/LSan, valgrind en tools.
- Empaquetado: `make install`, binario estático donde sea posible.
- Documentación de usuario y de migración.

Aceptación: CI matriz Linux/macOS/Windows; cero leaks en la suite; fuzzers sin
crashes en 24 h.

### Resumen de esfuerzo

| Alcance | Hitos | Estimación |
|---|---|---|
| MVP non-interactive (print/JSON/RPC) | M0-M5 | 18-26 semanas |
| Paridad de CLI interactiva | M0-M6 | diferido |
| Paridad funcional amplia | M0-M9 | 12-18 meses |

Son estimaciones de orden de magnitud, no compromisos. La paridad de
extensiones C/Lua y de `durable`/`chord` puede duplicar el extremo alto.

## 9. Verificación y paridad

### 9.1 Unitarios

- Un test por módulo, con CTest. Nombres `test_<modulo>_<caso>`.
- Cobertura objetivo: 80% en `core`, `ai`, `agent`; 70% en `coding`.
- Todo bug corregido agrega un test de regresión con referencia al issue.

### 9.2 Fixtures grabados

- SSE por proveedor: request esperado, chunks crudos, eventos esperados.
- Sesiones: reutilizar `packages/coding-agent/test/fixtures/*.jsonl`.
- Terminal: secuencias de entrada y frames esperados.
- Cada fixture lleva procedencia (commit de `pi`), licencia MIT y hash.

### 9.3 Diferencial pi vs tau

Harness que ejecuta el mismo escenario contra ambos binarios con el proveedor
`faux` y compara:

1. Secuencia de eventos RPC (parseada, no bytes).
2. Árbol de sesión resultante (normalizando IDs, timestamps y paths).
3. Tools ejecutadas, argumentos y resultados.
4. Exit codes y stderr (solo clases de error).

El harness vive en `test/differential/` y corre en CI para escenarios
deterministas. Los escenarios con red se marcan `manual`.

### 9.4 Fuzzing

- `libFuzzer` + ASan: JSON, SSE, frontmatter YAML, parser de keys, UTF-8,
  diff, markdown.
- Corpus inicial: fixtures y salidas reales anonimizadas.

### 9.5 TUI

- Tests de terminal con PTY y tmux, siguiendo
  `.pi/skills/interactive-testing.md`.
- Snapshots de frames por componente y por escenario.
- Matriz: Linux x86_64, macOS arm64, terminales `xterm-256color` y `screen`.

### 9.6 Seguridad

- `bash` sin interpolación de strings: `execve` con argv.
- Paths resueltos y normalizados; comportamiento de symlinks documentado.
- Credenciales `0600`, nunca en logs ni en mensajes de error.
- Fuzzing de parsers y revisión de límites de tamaño (sesión, tool output,
  imágenes).

## 10. Riesgos

| Riesgo | Impacto | Mitigación |
|---|---|---|
| Paridad sutil de eventos/colas | Alto | Diferencial desde M3, no al final |
| Explosión de máquinas de estado | Alto | Reactor único + tareas explícitas; prohibir callbacks anidados sin test |
| Drift de APIs de proveedor | Medio | Fixtures versionados + refresh mensual desde `pi` |
| Unicode/ancho de terminal | Medio | `utf8proc` + tabla `wcwidth` propia + tests |
| Renderer diferencial | Alto | Port fiel + snapshots; no rediseñar en M6 |
| Extensiones C/Lua incompatibles con pi | Alto | Contrato C/Lua documentado; no se promete compatibilidad TS |
| Windows | Medio | Capa `platform` desde M0; no mezclar `#ifdef` en lógica |
| Scope creep (`durable`, `chord`) | Alto | Fuera de alcance por defecto; requieren decisión explícita |
| Presión de licencias | Bajo | Inventario `third_party/LICENSES.md` |

## 11. Decisiones abiertas

1. **Extensiones**: confirmado Lua 5.4 embebido + ABI C versionada; host y UI
   implementados. LuaJIT se descarta por portabilidad/embedded. Un host
   JSON-RPC fuera de proceso queda como opción de aislamiento en desktop. Sin
   TypeScript/JavaScript/QuickJS.
2. **Plataformas**: ¿Linux primero y Windows solo si se pide? Propuesta: sí.
3. **Dependencias**: ¿`libcurl` de sistema o vendorizado? Propuesta: sistema,
   con versión mínima y fallback estático en releases.
4. **Auxiliares**: ¿`durable` y `chord` entran algún día? Propuesta: no, salvo
   que aparezca un caso de uso concreto.
5. **Compatibilidad de bytes**: ¿se exige JSONL byte a byte o solo semántica?
   Propuesta: semántica para RPC/eventos; byte a byte para sesiones cuando sea
   posible.
6. **Nombre del binario**: `tau` o `pi` con `PATH` alternativo. Propuesta:
   `tau` para evitar colisiones; alias opcional.

## 12. Fuera de alcance (inicial)

- Ejecutar extensiones TypeScript/JavaScript dentro del proceso (`jiti`,
  QuickJS, V8) o cargar bundles de npm.
- Bundles de npm, `pi update`, instaladores curl/powershell, binarios Bun.
- `durable` (conversaciones/tareas durables), `chord` (estado replicado),
  `env` (sandbox), `evals`, `telemetry` más allá de un adapter no-op.
- Export HTML completo y compartir sesiones.
- Proveedores/clasificadores sin fixture.
- Paridad de mensajes de error y logs.

## 13. Arranque de M0 (histórico)

Checklist concreta:

1. `CMakeLists.txt` con targets `tau`, `tau_core`, `tau_test`; flags estrictos.
2. `src/core/{err,str,buf,vec,map,arena,log}.c` + tests.
3. Vendorizar `yyjson` y `utf8proc` con hashes y licencias.
4. `src/core/json.*` con roundtrip y límites de profundidad/tamaño.
5. `src/platform/posix/` con clock, fs, path, proc.
6. `test/unit` + CTest; CI Linux gcc/clang con ASan/UBSan.
7. `tau --version` y `--help`; `AGENTS.md` con reglas del repo.

Al cerrar M0 se actualiza este documento con lo aprendido y se ajustan las
estimaciones de M1-M2.
