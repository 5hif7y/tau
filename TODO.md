# TODO - pendientes de tau

Fecha: 2026-11-04
Alcance confirmado: **solo servicios compatibles con las APIs de OpenAI y
Anthropic** — OpenAI Chat Completions, OpenAI Responses y Anthropic Messages,
con API key y base URL configurables. Todo lo demás (Gemini/Vertex, Bedrock,
Codex/ChatGPT, OAuth, catálogo remoto, etc.) queda **documentado como futuro**
con sus bases en el código, pero no se implementa ahora.

Estado: M0-M5 completados para el alcance non-interactive. M8 está cerrado para
ese alcance (extensiones C/Lua y MCP). M7a (`openai-responses`) está publicado
en `d41a94a`; el replay de razonamiento y la búsqueda difusa de modelos están
publicados en `bdda536` (`RESUMEN-52.md`). La auditoría del 2026-11-04
corrigió el replay de thinking de Anthropic, el pareo de tools al abortar y
varios bordes de `openai-responses` (`RESUMEN-53.md`; pendiente de publicar).
La lista operativa de proveedores se reduce a lo que hace falta para usar
servicios OpenAI/Anthropic-compatible.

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
- Replay de razonamiento en `openai-responses`: ids compuestos
  `call_id|fc_id`, firma del item de razonamiento con `encrypted_content`,
  `include`, backfill desde `response.completed` y regla de pareo seguro.
  Ver `RESUMEN-52.md`.
- Búsqueda difusa de modelos en `tau models list [query]` y `query` opcional
  en `get_available_models`. Ver `RESUMEN-52.md`.
- Replay de thinking de Anthropic: `thinking` firmado y `redacted_thinking`
  vuelven al request; thinking sin firma se degrada a texto; `signature_delta`
  se concatena. Ver `RESUMEN-53.md`.
- Turnos assistant con `stop_reason` `error`/`aborted` no se reenvían al
  proveedor (paridad con pi) y los tool calls restantes de un batch abortado
  reciben `tool_result` (`"Operation aborted"`). Ver `RESUMEN-53.md`.
- `openai-responses`: backfill de varios items de razonamiento, deltas de
  thinking conservados sin summary y `max_output_tokens` con mínimo de 16.
- 87/87 tests en local con Lua, Python y Node; 84/84 con `TAU_WITH_LUA=OFF`;
  ASan/UBSan+LSan 87/87.
- CI Linux y macOS verde para `6a30ac8` en los seis jobs. La rebanada de
  `openai-responses` está publicada en `d41a94a`; falta confirmar su CI.

## Auditoría 2026-11-04

Revisión del camino OpenAI/Anthropic-compatible (código, tests y docs). No
apareció nada crítico fuera de lo corregido en `RESUMEN-53.md`:

Corregido:

1. Anthropic descartaba los bloques de thinking al reenviar historial (fallaba
   el multi-turno con thinking + tools).
2. `signature_delta` reemplazaba la firma en vez de concatenarla.
3. `openai-responses` solo backfilleaba el primer item de razonamiento.
4. Un `output_item.done` sin summary borraba el thinking ya streameado.
5. `max_output_tokens` no respetaba el mínimo de 16.
6. Un abort a mitad de batch dejaba `tool_use` sin `tool_result`.
7. Los turnos abortados/con error se reenviaban al proveedor.
8. Faltaba cubrir la persistencia de `thinkingSignature` y del id compuesto.

Riesgos residuales (no son bugs conocidos):

- No hay test end-to-end de un tool call de Responses a través del agente real
  y la sesión; se verificó por inspección de `call.id`/`set_tool_result` y por
  los tests de aborto y persistencia.
- El replay de Anthropic depende de que el proveedor entregue firmas; sin
  firma el thinking viaja como texto.
- `cache_control`, headers beta y `stop_sequences` siguen pendientes (punto 3).
- La CI de las rebanadas publicadas no se pudo confirmar sin autenticación.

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

3. **Anthropic-compatible: paridad de features del API.**
   Verificar y, si falta, agregar lo que usan los proxies Anthropic Messages
   reales: `anthropic-beta`/headers configurables, `cache_control` en system y
   tools, y `stop_sequences`. Evaluar también el header
   `interleaved-thinking-2025-05-14` para modelos con thinking no adaptativo.
   (La autenticación `x-api-key`, la base URL y el replay de thinking ya
   funcionan.)

4. **Modelos declarados por el usuario.**
   La búsqueda y el listado ya existen (`models list [query]`,
   `get_available_models` con `query`), pero el catálogo sigue siendo estático.
   Cuando se implemente el bloque `providers` del punto 1, sus `models[]`
   deben entrar en `tau_ai_catalog_search`/`get_available_models` sin tocar
   CLI/RPC.

5. **Confirmar CI de las rebanadas publicadas.**
   `d41a94a` (`openai-responses`), `bdda536` (replay + búsqueda) y el commit de
   esta auditoría. Requiere acceso autenticado a los runs del repositorio.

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
- **Replay de razonamiento**: solo se reenvía si el item tiene `id` y
  `encrypted_content`; si el proveedor no los entrega, el turno sigue sin
  razonamiento previo (degradación segura). Historiales con tool calls sin
  `fc_*` omiten razonamiento e ids.
- **Thinking Anthropic sin firma**: se reenvía como bloque de texto, no como
  `thinking` (el API rechaza thinking sin firma).
- **Turnos abortados/con error**: quedan en la sesión y en el HTML, pero se
  omiten al construir requests posteriores.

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
