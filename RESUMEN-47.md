# RESUMEN-47 - UI de extensiones C/Lua (segunda rebanada de M8)

Fecha: 2026-11-02
Estado: implementado, publicado en `7f71c54` y verificado en CI Linux/macOS
(los seis jobs están verdes).

## Objetivo

Exponer `extension_ui_*` al host de extensiones C/Lua sin añadir una TUI al
core. La UI es un backend opcional que instala la aplicación anfitriona o el
modo RPC:

- `--print` y `--mode json` no instalan backend: los diálogos se cancelan y
  `notify`/`setStatus`/`setWidget`/`setTitle`/`set_editor_text` son no-ops.
- RPC emite `extension_ui_request`, espera `extension_ui_response` y sigue
  despachando controles mientras el diálogo está pendiente.
- La API C embebida puede instalar su propio backend síncrono.

## ABI pública

Añadido a `include/tau/extension.h`:

- `tau_extension_ui_method` con `select`, `confirm`, `input`, `editor`,
  `notify`, `setStatus`, `setWidget`, `setTitle` y `set_editor_text`.
- `tau_extension_ui_level` (`info`, `warning`, `error`).
- `tau_extension_ui_request` y `tau_extension_ui_response`.
- `tau_extension_ui` con `abi_version`, `ctx` prestado y un único callback
  `request`.
- `TAU_EXTENSION_UI_ABI_VERSION 1`.
- `tau_extension_host_set_ui()`, `tau_extension_context_has_ui()` y
  `tau_extension_context_ui()`.

Decisiones de ownership:

- El host copia la estructura `tau_extension_ui`; `ctx` sigue siendo prestado y
  debe vivir hasta reemplazar el backend o liberar el host.
- El backend asigna `response->value` con `malloc()`; el llamador lo libera.
- `timeout_ms == 0` significa sin timeout.
- Si el backend falla después de asignar `value`, el host libera el valor y
  devuelve el error.
- Sin backend, los diálogos devuelven `TAU_STATUS_OK` con
  `response->cancelled = true`; los métodos fire-and-forget devuelven
  `TAU_STATUS_OK` sin hacer nada.

## Host C

`src/ext/extension.c`:

- Valida ABI y callback al instalar el backend.
- Guarda una copia de la estructura y un flag `has_ui`.
- Despacha el request genérico al callback instalado.
- Limpia `response->value` si el backend devuelve error.
- Mantiene el comportamiento no-interactive cuando no hay backend.

## Lua

`src/ext/lua_host.c` añade `args.ui` a cada llamada de tool:

- `args.ui.available`.
- `select(title, options, timeout_ms)`.
- `confirm(title, message, timeout_ms)`.
- `input(title, placeholder, timeout_ms)`.
- `editor(title, prefill)`.
- `notify(message, level)`.
- `set_status(key, text)`.
- `set_widget(key, lines, above_editor)`.
- `set_title(title)`.
- `set_editor_text(text)`.

El contexto del tool se guarda en el registro Lua sólo durante `execute`. Los
closures de UI creados en una llamada no son válidos después de que la tool
retorna; si se usan, Lua devuelve un error explícito. Los errores del backend
se propagan como errores Lua y los buffers temporales se liberan antes del
`luaL_error`.

## RPC

`src/cli/rpc.c` instala un backend al entrar en `tau_rpc_loop()` y lo limpia
antes de salir:

- Emite eventos `extension_ui_request` con `id`, `method` y los campos de cada
  método (`title`, `options`, `message`, `placeholder`, `prefill`, `timeout`,
  `notifyType`, `statusKey`, `statusText`, `widgetKey`, `widgetLines`,
  `widgetPlacement`, `text`).
- Espera `extension_ui_response` por `id`.
- Ignora respuestas obsoletas y sigue esperando.
- Mientras espera, despacha `abort`, `steer`, `follow_up`, `clear_queue`,
  `prompt` con `streamingBehavior` y otros controles; los comandos no
  interactivos se difieren.
- `abort`, EOF y timeout cancelan el diálogo; EOF además aborta el agente.
- El timeout es total desde que se emite el request, no se reinicia al recibir
  controles intermedios.
- Si falla stdout, el error se propaga al host y al bucle RPC.

## Tests

- `test_extension`: backend falso C, tool `c_ui`, cancelación sin backend,
  ABI inválida, backend válido y conteo de notificaciones.
- `test_lua_extension`: backend falso, `lua_ui`, valores por defecto sin
  backend y setters fire-and-forget.
- `test/rpc_extension_ui.py`: servidor OpenAI-compatible local, tool `lua_ui`,
  respuestas a `select`/`confirm`/`input`/`editor`, requests fire-and-forget,
  timeout sin respuesta y verificación del resultado de la tool.
- `test/CMakeLists.txt`: `cli_rpc_extension_ui` sólo se registra con Python y
  Lua disponibles.

## Verificación local

- Linux GCC Debug: 80/80 CTest.
- Linux clang ASan/UBSan+LSan: 80/80 CTest con
  `ASAN_OPTIONS=detect_leaks=1`.
- `TAU_WITH_LUA=OFF`: 78/78 CTest.
- CI `7f71c54` (run 41398921465): Linux gcc/clang Debug y Release, Linux clang
  ASan/UBSan y macOS clang, los seis jobs verdes.

## Límites aceptados

- No hay TUI; el backend RPC es el único backend interactivo incluido.
- Las tools de extensión siguen siendo síncronas. Un diálogo bloquea el
  callback de la tool mientras el bucle RPC atiende controles.
- No hay comandos de extensión, MCP ni cuotas de CPU/memoria para Lua todavía.
- No hay compatibilidad con extensiones TypeScript/JavaScript.
