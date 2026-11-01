# TODO - pendientes de tau

Fecha: 2026-11-01
Estado: M0-M5 completados para el alcance non-interactive. M8 iniciado con el
host de extensiones C/Lua (ABI versionada, Lua 5.4 opcional, `--extension`).
Última rebanada funcional publicada: `8efb099` (tools asíncronas y DeepSeek),
con CI verde en los seis jobs (Linux gcc/clang Debug y Release, Linux clang
ASan/UBSan y macOS clang).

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
- DeepSeek como proveedor OpenAI-compatible: `deepseek-flash` y
  `deepseek-v4-pro`, con `DEEPSEEK_API_KEY`.
- Host de extensiones C/Lua de M8: ABI `TAU_EXTENSION_ABI_VERSION 1`,
  `tau_extension_host_*`, `--extension <path>`, carga `.so` con `dlopen` y
  scripts Lua 5.4 opcionales (`TAU_WITH_LUA=OFF` compila sin Lua).
- Interop con el `RpcClient` real de pi mediante shim stdio.
- 79/79 tests en local, incluidos los tests nuevos de extensiones C/Lua.
- CI Linux y macOS verde para `8efb099` en los seis jobs.

## Pendientes opcionales non-interactive

1. **`extension_ui_*`**: exponer los eventos de UI al host de extensiones C/Lua.
   La compatibilidad con extensiones TypeScript queda fuera de alcance.

## Hitos diferidos

2. **M6 (TUI)**: retomar después de validar o aceptar los pendientes
   non-interactive. Incluye raw mode/`termios`, renderer diferencial, editor,
   Markdown, keybindings, temas y `interactive-mode`.
3. **M7 (providers/auth)**: `openai-responses`, Azure, Google, Vertex, Mistral,
   Bedrock con SigV4, Codex con SSE/WebSocket, OAuth (PKCE, device code,
   refresh/storage) y catálogo con búsqueda difusa. DeepSeek ya está hecho.
4. **M8 (extensiones/MCP/codemode)**: host C/Lua completado en su primera
   rebanada. Falta cliente MCP stdio/HTTP, tools/resources, `extension_ui_*`,
   límites de CPU/memoria y sandbox reforzado para Lua; si se mantiene
   codemode, ese sandbox debe cubrirlo (sin QuickJS/JavaScript).
5. **M9 (plataformas/endurecimiento)**: Windows, `kqueue` opcional en macOS,
   fuzzing continuo, valgrind, empaquetado/instalación y documentación de
   migración.

## Decisiones confirmadas

- **Host de extensiones**: Lua 5.4 embebido + ABI C versionada. Lua 5.4 se
  detecta con `find_package(Lua 5.4 EXACT)` y es opcional con
  `TAU_WITH_LUA=OFF`. LuaJIT se descarta: es Lua 5.1, específico de
  arquitectura, usa memoria ejecutable para el JIT y complica el cross-compile
  embedded. Un host JSON-RPC fuera de proceso puede añadirse después para
  aislamiento en desktop. Sin TypeScript, JavaScript ni QuickJS.
- **Windows**: mantener Linux/macOS primero y Windows sólo si se pide (M9).
- **`durable`/`chord`**: fuera de alcance salvo que aparezca un caso de uso
  concreto.
- **Compatibilidad de bytes**: semántica para RPC/eventos y byte a byte para
  sesiones cuando sea posible.

## Límites aceptados (no son pendientes)

- **WebP sobredimensionado**: se omite con un hint. `stb` no decodifica WebP,
  así que no se puede redimensionar sin agregar otra dependencia. Decisión
  definitiva (2026-10-29).
- **Tools síncronas**: los callbacks `execute` siguen serializados para
  preservar el orden de eventos. Para overlap real hay que usar `start` +
  `tau_agent_tool_job_complete`; el worker no debe llamar a
  `tau_agent_tool_update` ni a otros hooks del agente desde otro hilo.
- **Jobs asíncronos y embedded**: el loop del agente bloquea mientras espera el
  job. El worker debe correr en otro hilo/tarea (pthread o RTOS); en un sistema
  single-thread sin event loop separado hay que usar `execute` síncrono.
- **Providers personalizados de la API C**: respuesta completa y streaming
  opcional de texto; no hay streaming de tool calls ni de thinking.
- **API C embebida**: no carga settings, trust, `AGENTS.md`/`CLAUDE.md`, skills
  ni prompt templates; el consumidor pasa `system_prompt`, `tools` y `cwd`.
- **`@file`**: aplica al primer prompt de `--print`/`--mode json`; RPC usa el
  array `images`.
- **`switch_session`**: rechaza sesiones cuyo cwd guardado difiere del cwd del
  proceso.
- **Writer de stdout**: cola acotada a 16 MiB; una cola llena devuelve
  `TAU_ERR_AGAIN`. `close` puede esperar si el consumidor nunca drena el pipe.
- **Extensiones**: sólo C y Lua. No se implementan TypeScript, JavaScript,
  QuickJS ni bundles npm. La primera rebanada expone tools, no comandos ni
  `extension_ui_*`; Lua no tiene cuotas de CPU/memoria todavía.

## Verificación

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure

# Sanitizers
cmake -S . -B build-san -DTAU_SANITIZE=ON -DCMAKE_C_COMPILER=clang
cmake --build build-san -j
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-san --output-on-failure
```

## Documentos relacionados

- `PLAN-1.md`: plan de acción inmediato y checklist histórico.
- `docs/PORT-PLAN.md`: plan completo M0-M9 y divergencias aceptadas.
- `README.md`: superficie de usuario y límites.
- `RESUMEN-46.md`: último resumen de implementación (host de extensiones C/Lua).
