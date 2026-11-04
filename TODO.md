# TODO - pendientes de tau

Fecha: 2026-11-04
Prioridad confirmada: **DeepSeek, Ollama y llama.cpp**. DeepSeek ya está
completo; Ollama y llama.cpp funcionan hoy como endpoints OpenAI-compatible,
pero les faltan comodidades (config persistente, sin API key, listado de
modelos y smoke real). El resto de servicios compatibles con OpenAI/Anthropic
(Azure, OpenRouter, Groq, Together, Fireworks, etc.) queda a futuro y no es
prioridad.

Estado: M0-M5 completados para el alcance non-interactive. M8 está cerrado para
ese alcance (extensiones C/Lua y MCP). `openai-responses` está publicado en
`d41a94a`; el replay de razonamiento y la búsqueda difusa en `bdda536`; la
auditoría del 2026-11-04 (replay de thinking Anthropic, pareo de tools al
abortar y bordes de Responses) en `2e39987`.

Este archivo es la lista operativa y transparente de lo que falta. El detalle
de diseño y las divergencias aceptadas están en `docs/PORT-PLAN.md`; el plan de
reanudación está en `PLAN-1.md`.

## Soporte actual (2026-11-04)

- **DeepSeek: completo.** `deepseek/deepseek-flash` y
  `deepseek/deepseek-v4-pro` con `openai-completions`, `DEEPSEEK_API_KEY`,
  reasoning, tools, usage y reintentos. Tests de wire y del adaptador OpenAI
  cubren el formato; falta solo un smoke manual opcional con clave real.
- **Ollama / llama.cpp: funcionan hoy** como servidores OpenAI-compatible:
  ```sh
  ./build/tau --print --model openai/llama3.1 \
      --base-url http://127.0.0.1:11434/v1 --api-key local "hola"
  ./build/tau --print --model openai/<modelo> \
      --base-url http://127.0.0.1:8080/v1 --api-key local "hola"
  ```
  Cualquier id de modelo bajo `openai` usa `openai-completions` aunque no esté
  en el catálogo. Verificado contra un servidor OpenAI-compatible de prueba
  (texto y streaming); no hay binarios de Ollama/llama.cpp en esta máquina para
  un smoke real. Faltan comodidades, no transporte: API key opcional, base URL
  persistente, listado/declaración de modelos y límites por modelo.
- **Resto de servicios compatibles**: a futuro. `--base-url` + `--api-key`
  permiten probar muchos de ellos hoy, pero sin configuración persistente.

## Hecho y verificado

- `--print`, `--mode json`, RPC JSONL y API C embebida.
- Adjuntos `@file` de texto e imágenes en `--print`/`--mode json`.
- Imágenes base64 normalizadas/redimensionadas en RPC y API C.
- Providers personalizados en la API C, con respuesta completa y streaming
  opcional de texto mediante `emit_text`/`emit_ctx`.
- stdout no bloqueante con cola acotada y hilo escritor, usado por CLI y RPC.
- API asíncrona de tools (`start` + `tau_agent_tool_job_complete`) con overlap
  real, cancelación cooperativa y tests de dos jobs concurrentes.
- `anthropic-messages`, `openai-completions` y `openai-responses` completos
  (texto, thinking, tool calls, retries, cancelación).
- DeepSeek (`deepseek-flash`, `deepseek-v4-pro`, `DEEPSEEK_API_KEY`).
- Ollama/llama.cpp por endpoint OpenAI-compatible con `--base-url` y un id de
  modelo arbitrario bajo el proveedor `openai` (verificado con mock).
- Base URL y API key por flags (`--base-url`, `--api-key`) en CLI, RPC y API C;
  precedencia `--api-key` → `~/.pi/agent/auth.json` → variable de entorno.
- Auth con archivo para API keys y mapa de variables de entorno que ya incluye
  `OPENAI_API_KEY`, `ANTHROPIC_API_KEY`, `OPENROUTER_API_KEY`, `GROQ_API_KEY`,
  `XAI_API_KEY`, `MISTRAL_API_KEY`, `GOOGLE_API_KEY` y `DEEPSEEK_API_KEY`.
- Host de extensiones C/Lua de M8: ABI `TAU_EXTENSION_ABI_VERSION 1`,
  `--extension <path>`, Lua 5.4 opcional (`TAU_WITH_LUA=OFF`), UI, comandos,
  cuotas y sandbox.
- Cliente MCP non-interactive: stdio y HTTP streamable, tools y resources,
  configuración compatible con pi, sin OAuth ni codemode.
- Interop con el `RpcClient` real de pi mediante shim stdio.
- Replay de razonamiento en `openai-responses`: ids compuestos
  `call_id|fc_id`, firma con `encrypted_content`, `include`, backfill y pareo
  seguro (`RESUMEN-52.md`).
- Replay de thinking Anthropic (`thinking` firmado y `redacted_thinking`),
  concatenación de `signature_delta` y degradación de thinking sin firma a
  texto (`RESUMEN-53.md`).
- Tool calls pareadas al abortar (secuencial y paralelo) y turnos
  abortados/con error omitidos al construir requests (`RESUMEN-53.md`).
- Búsqueda difusa de modelos en `tau models list [query]` y `query` opcional en
  `get_available_models` (`RESUMEN-52.md`).
- 87/87 tests en local con Lua, Python y Node; 84/84 con `TAU_WITH_LUA=OFF`;
  ASan/UBSan+LSan 87/87.
- CI Linux y macOS verde para `6a30ac8` en los seis jobs. Las rebanadas
  posteriores (`d41a94a`, `bdda536`, `2e39987`) están publicadas; falta
  confirmar su CI.

## Auditoría 2026-11-04

Revisión del camino OpenAI/Anthropic-compatible (código, tests y docs).
Corregido en `RESUMEN-53.md`:

1. Anthropic descartaba los bloques de thinking al reenviar historial.
2. `signature_delta` reemplazaba la firma en vez de concatenarla.
3. `openai-responses` solo backfilleaba el primer item de razonamiento.
4. Un `output_item.done` sin summary borraba el thinking ya streameado.
5. `max_output_tokens` no respetaba el mínimo de 16.
6. Un abort a mitad de batch dejaba `tool_use` sin `tool_result`.
7. Los turnos abortados/con error se reenviaban al proveedor.
8. Faltaba cubrir la persistencia de `thinkingSignature` y del id compuesto.

Los riesgos residuales de esa auditoría pasan a ser tareas del punto 4.

## Pendiente inmediato

Ordenado por la prioridad confirmada.

1. **Ollama / llama.cpp de primera clase.**
   Hoy funcionan con flags, pero cada invocación necesita `--base-url` y una
   API key dummy. Tareas:
   - **Keyless local**: si el endpoint es local y no hay credencial, omitir la
     cabecera `Authorization` (o agregar `--no-auth`) sin romper los proveedores
     remotos que sí exigen clave.
   - **Configuración persistente**: bloque `providers`/`models` en
     `~/.pi/agent/settings.json` y `<cwd>/.pi/settings.json` con
     `{ id, baseUrl, api, apiKeyEnv?, models[] }`, para no repetir flags.
   - **Listado de modelos**: `models list` incluye los modelos declarados y,
     opcionalmente, consulta `GET /v1/models` del endpoint local.
   - **Límites por modelo**: `contextWindow`, `maxTokens`, imágenes y
     reasoning declarados por el usuario, usados por compactación y
     normalización de imágenes.
   - **Compatibilidad**: verificar `stream_options.include_usage` y
     `reasoning_effort` contra Ollama y llama.cpp reales; si un servidor los
     rechaza, omitirlos para endpoints locales.
   - **Tests y docs**: test de compatibilidad en CI contra un mock
     OpenAI-compatible y smoke opt-in con `ollama`/`llama-server` reales;
     recetas de uso en README.

2. **Anthropic-compatible: paridad de features del API (antes punto 3).**
   Verificar y, si falta, agregar lo que usan los proxies Anthropic Messages
   reales: `anthropic-beta`/headers configurables, `cache_control` en system y
   tools, y `stop_sequences`. Evaluar el header
   `interleaved-thinking-2025-05-14` para modelos con thinking no adaptativo.
   (La autenticación `x-api-key`, la base URL y el replay de thinking ya
   funcionan.)

3. **Modelos declarados por el usuario (antes punto 4).**
   La búsqueda y el listado ya existen (`models list [query]`,
   `get_available_models` con `query`), pero el catálogo sigue siendo estático.
   El bloque `providers`/`models` del punto 1 debe alimentar
   `tau_ai_catalog_search`/`get_available_models` sin tocar CLI/RPC. Es la
   pieza que hace que Ollama/llama.cpp muestren sus modelos.

4. **Cerrar los riesgos residuales de la auditoría.**
   - **Test end-to-end de Responses**: un tool call real a través del agente,
     la sesión y el segundo turno (hoy hay tests del adaptador, del agente con
     scripts y de persistencia, pero no el recorrido completo).
   - **Compatibilidad local**: confirmar `stream_options`/`reasoning_effort`
     con Ollama y llama.cpp reales (depende del punto 1).
   - **Firma Anthropic**: el replay depende de que el proveedor entregue
     firmas; agregar un test/fixture que fije la degradación a texto cuando no
     las hay y documentar el límite.
   - **Smoke DeepSeek**: script/manual documentado con `DEEPSEEK_API_KEY`
     (no puede correr en CI sin secreto).

5. **Confirmar CI de las rebanadas publicadas (antes punto 5).**
   `d41a94a` (`openai-responses`), `bdda536` (replay + búsqueda) y `2e39987`
   (auditoría). Requiere acceso autenticado a los runs del repositorio.

## Futuro (no prioridad ahora)

Bases existentes para retomarlo sin rehacer el diseño:

- **Registro de providers**: `src/ai/provider.c` (`tau_ai_provider` con
  `api` + `stream`). Agregar un proveedor es un módulo nuevo, una entrada en
  el registro y tests con `test/support/test_server.c`.
- **Contrato normalizado**: `src/ai/types.h` (`tau_ai_request`,
  `tau_ai_message`, eventos, usage). Cualquier API se adapta a ese contrato.
- **Plantillas de transporte**: `src/ai/openai.c` (Chat Completions) y
  `src/ai/openai_responses.c` (Responses) tienen request builder, SSE,
  retries, timeouts y cancelación reutilizables.
- **Auth**: `src/ai/auth.c` ya resuelve `--api-key`, `auth.json` y variables
  de entorno, y tiene el mapa de proveedores. No hay flujos OAuth.
- **Flags**: `--base-url` y `--api-key` ya llegan a CLI, RPC y API C.
- **Catálogo**: `src/ai/model.c` es estático; el bloque `providers` del punto 1
  será la primera fuente de modelos externos.

| Futuro | Qué falta | Base existente |
|---|---|---|
| Azure OpenAI | `api-key`, `api-version`, URL de deployment | `openai.c` + `openai_responses.c` |
| OpenRouter / Groq / Together / Fireworks / xAI | configuración persistente y catálogo; el transporte OpenAI-compatible ya funciona con flags | `openai.c` + auth env map |
| Google Generative AI | adaptador Gemini (contenido/partes, SSE propio) | registro + `types.h` + `auth.c` |
| Google Vertex | ídem + auth de cuenta de servicio/OAuth | ídem + `GOOGLE_API_KEY` |
| Mistral (API nativa) | adaptador nativo; su endpoint OpenAI-compatible se cubre con endpoints custom | `provider.c` + `openai.c` |
| AWS Bedrock (Converse) | adaptador + firma SigV4 y credenciales AWS | `core/http` + `provider.c` |
| OpenAI Codex / ChatGPT | SSE + WebSocket, `openai-codex-responses`, OAuth (PKCE/device) | `openai_responses.c` + `auth.c` |
| OAuth en general | PKCE, callback server, device code, refresh, storage | `auth.c` (solo archivo de keys) |
| GitHub Copilot | OAuth + API compatible | `auth.c` + `openai.c` |
| Catálogo remoto | descarga/merge del catálogo de pi | `model.c` estático |
| MCP `tool_search` / codemode | índices y ejecución sandbox | MCP actual + sandbox Lua |
| M6 (TUI) | raw mode, renderer diferencial, editor, Markdown, keybindings, temas | M5 non-interactive + RPC |
| M9 (plataformas) | Windows, `kqueue` opcional, fuzzing, valgrind, empaquetado | CI Linux/macOS actual |

Estos ítems no se implementan hasta que se pidan explícitamente.

## Decisiones confirmadas

- **Prioridad de proveedores**: DeepSeek (hecho), Ollama y llama.cpp. El resto
  de APIs compatibles OpenAI/Anthropic queda a futuro; nada de OAuth ni APIs
  propietarias por ahora.
- **Host de extensiones**: Lua 5.4 embebido + ABI C versionada; LuaJIT
  descartado (Lua 5.1, JIT específico de arquitectura, memoria ejecutable).
- **Windows**: Linux/macOS primero; Windows solo si se pide (M9).
- **`durable`/`chord`**: fuera de alcance salvo caso de uso concreto.
- **Compatibilidad de bytes**: semántica para RPC/eventos y byte a byte para
  sesiones cuando sea posible.

## Límites aceptados (no son pendientes)

- **WebP sobredimensionado**: se omite con un hint. `stb` no decodifica WebP.
- **Tools síncronas**: los callbacks `execute` siguen serializados para
  preservar el orden de eventos. Para overlap real: `start` +
  `tau_agent_tool_job_complete`.
- **Jobs asíncronos y embedded**: el loop del agente bloquea mientras espera el
  job; el worker debe correr en otro hilo/tarea.
- **Providers personalizados de la API C**: respuesta completa y streaming
  opcional de texto; no hay streaming de tool calls ni de thinking.
- **API C embebida**: no carga settings, trust, `AGENTS.md`/`CLAUDE.md`, skills
  ni prompt templates; el consumidor pasa `system_prompt`, `tools` y `cwd`.
- **`@file`**: aplica al primer prompt de `--print`/`--mode json`; RPC usa el
  array `images`.
- **`switch_session`**: rechaza sesiones cuyo cwd guardado difiere del cwd del
  proceso.
- **Writer de stdout**: cola acotada a 16 MiB; una cola llena devuelve
  `TAU_ERR_AGAIN`.
- **Extensiones**: solo C y Lua.
- **Cuotas Lua**: presupuesto de instrucciones por callback, no timeout de
  reloj; las extensiones C nativas no están aisladas por estas cuotas.
- **Replay de razonamiento**: solo se reenvía si el item tiene `id` y
  `encrypted_content`; si el proveedor no los entrega, el turno sigue sin
  razonamiento previo (degradación segura). Historiales con tool calls sin
  `fc_*` omiten razonamiento e ids.
- **Thinking Anthropic sin firma**: se reenvía como bloque de texto, no como
  `thinking` (el API rechaza thinking sin firma).
- **Turnos abortados/con error**: quedan en la sesión y en el HTML, pero se
  omiten al construir requests posteriores.
- **Endpoints locales**: hoy requieren una API key dummy; el soporte keyless es
  parte del punto 1.

## Verificación

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure

# Sanitizers
cmake -S . -B build-san -DTAU_SANITIZE=ON -DCMAKE_C_COMPILER=clang
cmake --build build-san -j
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-san --output-on-failure

# Sin Lua
cmake -S . -B build-nolua -DTAU_WITH_LUA=OFF
cmake --build build-nolua -j
ctest --test-dir build-nolua --output-on-failure
```

## Documentos relacionados

- `PLAN-1.md`: plan de acción inmediato y checklist histórico.
- `docs/PORT-PLAN.md`: plan completo M0-M9 y divergencias aceptadas.
- `README.md`: superficie de usuario y límites.
- `RESUMEN-53.md`: último resumen (auditoría y correcciones).
- `RESUMEN-52.md`: replay de razonamiento y búsqueda de modelos.
- `RESUMEN-51.md`: provider `openai-responses`.
- `RESUMEN-50.md`: cliente MCP y cierre non-interactive de M8.
- `RESUMEN-49.md`: cuotas y sandbox de Lua.
