# TODO - pendientes de tau

Fecha: 2026-10-31
Estado: M0-M5 completados para el alcance non-interactive. Última rebanada
funcional: `d9b197d` (writer de stdout), con CI verde en los seis jobs (Linux
gcc/clang Debug y Release, Linux clang ASan/UBSan y macOS clang).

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
- Interop con el `RpcClient` real de pi mediante shim stdio.
- 75/75 tests en local (70 base + 4 Python + `cli_rpc_pi_client`).
- CI Linux y macOS verde para `d9b197d` en los seis jobs.

## Pendientes opcionales non-interactive

Ordenados por impacto. Ninguno bloquea el alcance actual ni M6.

1. **Tools asíncronas**: API de callbacks asíncronos para permitir overlap real.
   Hoy los callbacks C son síncronos y sólo se conserva el orden de eventos de
   `pi`.
2. **`extension_ui_*`**: exponer los eventos de UI de extensiones que usa `pi`.
   La compatibilidad completa con extensiones TypeScript depende de la decisión
   de host de M8 y no se implementa hasta entonces.

## Hitos diferidos

3. **M6 (TUI)**: retomar después de validar o aceptar los pendientes
   non-interactive. Incluye raw mode/`termios`, renderer diferencial, editor,
   Markdown, keybindings, temas y `interactive-mode`.
4. **M7 (providers/auth)**: `openai-responses`, Azure, Google, Vertex, Mistral,
   Bedrock con SigV4, Codex con SSE/WebSocket, OAuth (PKCE, device code,
   refresh/storage) y catálogo con búsqueda difusa.
5. **M8 (extensiones/MCP/codemode)**: host de extensiones fuera de proceso,
   extensiones C vía `dlopen`, cliente MCP stdio/HTTP, tools/resources y
   codemode con QuickJS o sandbox externo.
6. **M9 (plataformas/endurecimiento)**: Windows, `kqueue` opcional en macOS,
   fuzzing continuo, valgrind, empaquetado/instalación y documentación de
   migración.

## Decisiones pendientes

- **Host de extensiones**: JSON-RPC fuera de proceso (recomendado), QuickJS
  embebido o ABI C. Afecta M8 y la compatibilidad con extensiones TypeScript.
- **Windows**: mantener Linux/macOS primero y Windows sólo si se pide (M9).
- **`durable`/`chord`**: fuera de alcance salvo que aparezca un caso de uso
  concreto.
- **Compatibilidad de bytes**: semántica para RPC/eventos y byte a byte para
  sesiones cuando sea posible.

## Límites aceptados (no son pendientes)

- **WebP sobredimensionado**: se omite con un hint. `stb` no decodifica WebP,
  así que no se puede redimensionar sin agregar otra dependencia. Decisión
  definitiva (2026-10-29).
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
- `RESUMEN-44.md`: último resumen de implementación (writer de stdout).
