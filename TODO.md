# TODO - pendientes de tau

Fecha: 2026-11-04
Estado: M0-M5 completados para el alcance non-interactive. M8 sigue abierto:
el host C/Lua (ABI versionada, Lua 5.4 opcional y `--extension`), la UI de
extensiones (`extension_ui_*`) y los comandos (`/<name>`) están completos en
CLI/RPC; el aislamiento de Lua (cuotas y sandbox) también está completo. Falta
el follow-up non-interactive de MCP. Última rebanada funcional publicada:
`6f8ba64`; último commit verificado: `03497e8`, con CI verde en los seis jobs
(Linux gcc/clang Debug y Release, Linux clang ASan/UBSan y macOS clang).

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
- UI de extensiones C/Lua: `tau_extension_ui_*`, `args.ui` en Lua,
  `extension_ui_request`/`extension_ui_response` en RPC, cancelación por
  abort/EOF/timeout y no-ops en `--print`/`--mode json`.
- Comandos de extensión C/Lua: `tau_extension_command`, `/<name> [args]`,
  resultados con `prompt`/`error`, display names duplicados (`name:2`), UI en
  comandos, `get_commands` con `source:"extension"`, disposiciones
  `handled`/`started` y abort durante un diálogo de comando.
- Aislamiento de Lua: cuotas configurables de memoria (allocator propio) e
  instrucciones por callback, sandbox sin `io`/`os`/`package`/`debug`/
  `coroutine`/`load`/`require`/`dofile`/`loadfile`, sin `string.dump`, `print`
  redirigido a stderr y `pcall`/`xpcall` que no pueden ocultar el agotamiento
  de CPU.
- Interop con el `RpcClient` real de pi mediante shim stdio.
- 81/81 tests en local con Lua, Python y Node; 78/78 con `TAU_WITH_LUA=OFF`;
  ASan/UBSan+LSan 81/81.
- CI Linux y macOS verde para `03497e8` en los seis jobs.

## Pendiente non-interactive (cierre de M8)

M8 sólo mantiene abierto MCP. Al completarlo queda cerrado para el alcance
non-interactive, salvo los límites aceptados de abajo.

1. **MCP**: cliente stdio y HTTP streamable; exponer tools y resources al
   agente. Incluye configuración y tests offline contra servidores locales.
   Si se mantiene codemode, debe ejecutarse dentro del sandbox de Lua.

## Hitos diferidos

2. **M6 (TUI)**: retomar después de validar o aceptar el pendiente
   non-interactive. Incluye raw mode/`termios`, renderer diferencial, editor,
   Markdown, keybindings, temas y `interactive-mode`.
3. **M7 (providers/auth)**: `openai-responses`, Azure, Google, Vertex, Mistral,
   Bedrock con SigV4, Codex con SSE/WebSocket, OAuth (PKCE, device code,
   refresh/storage) y catálogo con búsqueda difusa. DeepSeek ya está hecho.
4. **M9 (plataformas/endurecimiento)**: Windows, `kqueue` opcional en macOS,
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
  QuickJS ni bundles npm. El host expone tools, comandos y UI.
- **Cuotas Lua**: la cuota de CPU es un presupuesto de instrucciones por
  callback, no un timeout de reloj; las extensiones C nativas son código
  confiable y no están aisladas por estas cuotas.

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
- `RESUMEN-49.md`: último resumen de implementación (cuotas y sandbox de Lua).
