# TODO - pendientes de tau

Fecha: 2026-11-04
Alcance confirmado: **solo servicios compatibles con las APIs de OpenAI y
Anthropic** — OpenAI Chat Completions, OpenAI Responses y Anthropic Messages,
con API key y base URL configurables. Todo lo demás (Gemini/Vertex, Bedrock,
Codex/ChatGPT, OAuth, catálogo remoto, etc.) queda **documentado como futuro**
con sus bases en el código, pero no se implementa ahora.

Estado: M0-M5 completados para el alcance non-interactive. M8 está cerrado para
ese alcance (extensiones C/Lua y MCP). M7a (`openai-responses`) está publicado
en `d41a94a`. La lista operativa de proveedores se reduce a lo que hace falta
para usar servicios OpenAI/Anthropic-compatible.

Este archivo es la lista operativa y transparente de lo que falta. El detalle
de diseño y las divergencias aceptadas están en `docs/PORT-PLAN.md`; el plan de
reanudación está en `PLAN-1.md`.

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
- DeepSeek como proveedor OpenAI-compatible: `deepseek-flash` y
  `deepseek-v4-pro`, con `DEEPSEEK_API_KEY`.
- Base URL y API key por flags (`--base-url`, `--api-key`) en CLI, RPC y API C;
  precedencia `--api-key` → `~/.pi/agent/auth.json` → variable de entorno.
- Auth con archivo para API keys y mapa de variables de entorno que ya incluye
  `OPENAI_API_KEY`, `ANTHROPIC_API_KEY`, `OPENROUTER_API_KEY`, `GROQ_API_KEY`,
  `XAI_API_KEY`, `MISTRAL_API_KEY`, `GOOGLE_API_KEY` y `DEEPSEEK_API_KEY`.
- Host de extensiones C/Lua de M8: ABI `TAU_EXTENSION_ABI_VERSION 1`,
  `tau_extension_host_*`, `--extension <path>`, carga `.so` con `dlopen` y
  scripts Lua 5.4 opcionales (`TAU_WITH_LUA=OFF` compila sin Lua), UI,
  comandos, cuotas y sandbox.
- Cliente MCP non-interactive: stdio y HTTP streamable, tools y resources,
  configuración compatible con pi, sin OAuth ni codemode.
- Interop con el `RpcClient` real de pi mediante shim stdio.
- 84/84 tests en local con Lua, Python y Node; 81/81 con `TAU_WITH_LUA=OFF`;
  ASan/UBSan+LSan 84/84.
- CI Linux y macOS verde para `6a30ac8` en los seis jobs. La rebanada de
  `openai-responses` está publicada en `d41a94a`; falta confirmar su CI.

## Pendiente inmediato (en alcance)

Ordenado por valor para el uso real: OpenAI/Anthropic-compatible con API key.

1. **Endpoints compatibles arbitrarios (settings + CLI).**
   Hoy `--model` acepta ids desconocidos bajo `anthropic`/`openai`/`deepseek`,
   pero no se puede declarar un proveedor nuevo ni elegir el API para ids
   fuera del catálogo. Hace falta:
   - bloque `providers` en `~/.pi/agent/settings.json` y `<cwd>/.pi/settings.json`
     con `{ id, baseUrl, api, apiKeyEnv | apiKeyFile, headers, models[] }`;
   - `api` limitado a `openai-completions`, `openai-responses` y
     `anthropic-messages`;
   - `models[]` con `id`, `name`, `contextWindow`, `maxTokens`, `reasoning`,
     `supportsTools`, `supportsImages` (los límites de imagen pueden usar los
     defaults actuales);
   - flag `--api <api>` para forzar el API con `--base-url`, y
     `--provider <id>` cuando el id no sea un proveedor conocido;
   - validación de colisiones con el catálogo y de credenciales.
   Esto habilita OpenRouter, Groq, Together, Fireworks, Ollama, vLLM, LM Studio,
   llama.cpp y cualquier proxy OpenAI/Anthropic sin tocar código.

2. **Azure OpenAI.**
   Es OpenAI sobre Azure: reutiliza los módulos actuales con
   `Authentication: api-key`, URL `/openai/deployments/<deployment>/...` y
   `api-version`. Tareas:
   - variante de URL/headers para `openai-completions` y `openai-responses`;
   - modelo de catálogo/entrada custom con `baseUrl` y `deployment`;
   - test offline contra el servidor de fixtures.

3. **Replay de razonamiento en `openai-responses`.**
   Hoy no se reenvían los items de razonamiento porque tau guarda solo el
   `call_id`; una conversación Responses stateless necesita los ids pareados
   `rs_*`/`fc_*` y `encrypted_content`. Sin esto el modelo pierde su
   razonamiento previo en cada turno. Tareas:
   - conservar `item.id` y `encrypted_content` en la tool call/session;
   - emitir `reasoning` + `function_call` pareados en `input`;
   - test de dos turnos con respuesta grabada.
   Mientras no se haga, el límite actual queda documentado.

4. **Catálogo y `--list-models` para modelos custom.**
   Con el punto 1, `get_available_models`/`models list` deben listar los
   modelos declarados por el usuario y permitir búsqueda difusa por nombre/id,
   sin reemplazar el catálogo estático.

5. **Anthropic-compatible: paridad de features del API.**
   Verificar y, si falta, agregar lo que usan los proxies Anthropic Messages
   reales: `anthropic-beta`/headers configurables, `cache_control` en system y
   tools, y `stop_sequences`. (La autenticación `x-api-key` y la base URL ya
   funcionan.)

## Futuro (documentado, no se implementa ahora)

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
- **Catálogo**: `src/ai/model.c` es estático; no hay refresco remoto.

| Fuera de alcance | Qué falta | Base existente |
|---|---|---|
| Google Generative AI | adaptador Gemini (contenido/partes, SSE propio) | registro + `types.h` + `auth.c` |
| Google Vertex | ídem + auth de cuenta de servicio/OAuth | ídem + `GOOGLE_API_KEY` en el mapa |
| Mistral (API nativa) | adaptador nativo; su endpoint OpenAI-compatible ya se cubre con endpoints custom | `provider.c` + `openai.c` |
| AWS Bedrock (Converse) | adaptador + firma SigV4 y credenciales AWS | `core/http` + `provider.c` |
| OpenAI Codex / ChatGPT | SSE + WebSocket, `openai-codex-responses`, OAuth (PKCE/device) | `openai_responses.c` + `auth.c` |
| OAuth en general | PKCE, callback server, device code, refresh, storage | `auth.c` (solo archivo de keys) |
| GitHub Copilot | OAuth + API compatible | `auth.c` + `openai.c` |
| Catálogo remoto | descarga/merge del catálogo de pi y búsqueda difusa | `model.c` estático |
| MCP `tool_search` / codemode | índices y ejecución sandbox | MCP actual + sandbox Lua |
| M6 (TUI) | raw mode, renderer diferencial, editor, Markdown, keybindings, temas | M5 non-interactive + RPC |
| M9 (plataformas) | Windows, `kqueue` opcional, fuzzing, valgrind, empaquetado | CI Linux/macOS actual |

Estos ítems quedan como base documentada: no agregar adaptadores ni flujos
OAuth hasta que se pida explícitamente.

## Decisiones confirmadas

- **Alcance de proveedores**: solo APIs compatibles OpenAI/Anthropic con API
  key. Nada de OAuth ni de APIs propietarias por ahora.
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
- **`openai-responses` sin replay de razonamiento**: ver pendiente 3.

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
- `RESUMEN-51.md`: último resumen de implementación (`openai-responses`).
- `RESUMEN-50.md`: cliente MCP y cierre non-interactive de M8.
- `RESUMEN-49.md`: cuotas y sandbox de Lua.
