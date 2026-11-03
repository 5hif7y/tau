# RESUMEN-48 - Comandos de extensión C/Lua (tercera rebanada de M8)

Fecha: 2026-11-03
Estado: implementado, publicado en `6f8ba64` y verificado en CI Linux/macOS
(run 41570315085; los seis jobs están verdes).

## Objetivo

Completar el host de extensiones de M8 con comandos invocables desde un prompt
que empieza por `/<name>`, sin añadir una TUI ni JavaScript/TypeScript. Un
comando puede usar la misma UI que una tool y puede devolver un prompt opcional
para iniciar un turno normal del agente.

## ABI pública

Añadido a `include/tau/extension.h`:

- `tau_extension_command` con `abi_version`, `name`, `description`, `execute`
  y `userdata`.
- `tau_extension_command_fn` con la firma:
  `int execute(tau_extension_context *ctx, const char *args,
  tau_extension_command_result *result, void *userdata)`.
- `tau_extension_host_register_command()`, `command_count()` y `command_at()`.
- `tau_extension_host_find_command()` por nombre de invocación.
- `tau_extension_host_execute_command()` y el resultado opaco
  `tau_extension_command_result`.
- `tau_extension_command_result_set_prompt()`, `set_error()`, `prompt()`,
  `error()` y `free()`.

El ABI de comandos usa `TAU_EXTENSION_ABI_VERSION` (1), el mismo contrato
versionado que las tools. El host copia el nombre y la descripción; `userdata`
sigue siendo propiedad de la extensión y debe vivir hasta liberar el host.

Los nombres base duplicados se desambiguan en orden de registro:
`review`, `review:2`, `review:3`, etc. El nombre devuelto por
`tau_extension_host_command_at()` es el nombre de invocación.

Un resultado puede contener:

- `prompt` no vacío: el frontend lo ejecuta como prompt normal del agente.
- `prompt` vacío o ausente: el comando ya fue manejado y no inicia un turno.
- `error` no vacío: el comando falla; el frontend lo reporta.

## Comandos C

`src/ext/extension.c`:

- Indexa comandos junto a las tools y trunca/libera ambos en rollback y en
  `tau_extension_host_free()`.
- Valida ABI y callback antes de registrar.
- Implementa el parseo compartido `tau_extension_host__match_command()`, que
  reconoce `/<name> [args]` sin asignar memoria y devuelve los argumentos.
- Ejecuta el handler con `tau_extension_context` (cwd y UI disponibles);
  `update` no es válido y `aborted` siempre es falso para comandos.
- Rellena un error genérico si el handler devuelve distinto de cero sin haber
  asignado uno.
- Revierte tools y comandos registrados si falla una carga de extensión.

## Comandos Lua

`src/ext/lua_host.c` acepta ahora `tools`, `commands`, o ambos. Debe existir al
menos uno de los dos. Cada comando Lua tiene `name`, `description` opcional y
`execute`.

`execute` recibe `{ arguments, cwd, ui }` y puede devolver:

- `nil`: manejado sin prompt.
- un string: se usa como prompt.
- una tabla con `prompt` y/o `error`.

Los closures de UI se crean por llamada y sólo son válidos durante el callback
del comando. `args.ui` expone los mismos métodos que en tools.

## CLI

`src/cli/main.c` detecta un comando de extensión antes de cargar settings/auth
y antes de procesar el prompt normal:

- Si no devuelve prompt, `--print`/`--mode json` terminan con código 0 sin
  llamar al provider.
- Si devuelve prompt, se sustituye el texto original y sigue el flujo existente
  de attachments, skills, prompt templates, sesión y agente.
- Un error de comando termina con código distinto de cero y un mensaje en
  stderr.
- Sin backend de UI, los diálogos se cancelan y las notificaciones son no-ops.

## RPC

`src/cli/rpc.c`:

- `get_commands` añade los comandos de extensión con
  `source: "extension"` y `sourceInfo.path: "extension"`.
- Un `prompt` que empieza por `/<name>` ejecuta el comando antes de crear el
  agente.
- Si no hay prompt, responde `{ disposition: "handled" }`.
- Si hay prompt, responde `{ disposition: "started" }` y ejecuta un turno
  normal con el flujo preflight existente.
- Los errores de comando se responden como error RPC.
- Los diálogos de comando emiten `extension_ui_request` y esperan
  `extension_ui_response`, reutilizando el backend RPC.
- Mientras un comando espera UI no hay agente (`ui_agent == NULL`). Las rutas
  de EOF, timeout y abort ya no desreferencian un agente nulo.
- Un control `abort` durante un diálogo de comando activa `ui_cancel`, cancela
  el diálogo y permite que el comando termine como `handled`.
- Otros controles que requieren agente se rechazan mientras el comando espera.

## Tests

- `test/test_extension.c`: registro de comandos C, nombres duplicados,
  ejecución con argumentos/cwd, errores, ABI inválida, rollback de comandos y
  comando compartido cargado desde `sample_c.c`.
- `test/test_lua_extension.c`: comandos Lua con prompt por tabla, retorno de
  string, error, notificación UI, extensión sólo con comandos, rechazo de una
  extensión vacía y UI durante un comando.
- `test/fixtures/extensions/sample.lua`: cinco comandos (`lua_cmd`,
  `lua_cmd_string`, `lua_cmd_error`, `lua_cmd_note`, `lua_cmd_ui`) además de
  las tools existentes.
- `test/fixtures/extensions/sample_c.c`: tool compartida más `c_shared_cmd`.
- `test/fixtures/extensions/commands_only.lua`: extensión sin tools.
- `test/fixtures/extensions/empty.lua`: extensión sin tools ni comandos.
- `test/rpc_extension_commands.py`: `get_commands`, comando que inicia turno,
  comando manejado, error, diálogo de comando y abort durante el diálogo.
- `test/CMakeLists.txt`: registra `cli_rpc_extension_commands` con Python y
  Lua disponibles.

## Verificación local

- Linux GCC Debug: 81/81 CTest con Lua, Python y Node.
- Linux clang ASan/UBSan+LSan: 81/81 CTest con
  `ASAN_OPTIONS=detect_leaks=1`.
- `TAU_WITH_LUA=OFF`: 78/78 CTest.
- `test_extension`: 88 checks.
- `test_lua_extension`: 60 checks.
- Manual CLI: `/lua_cmd hello` ejecuta el agente; `/lua_cmd_note hi` termina 0
  sin output en texto y sin eventos en `--mode json`.
- CI Linux/macOS: run 41570315085 para `6f8ba64`, seis jobs verdes (Linux
  gcc/clang Debug y Release, Linux clang ASan/UBSan y macOS clang).

## Límites aceptados

- No hay TUI; el backend RPC es el único backend interactivo incluido.
- En RPC, los comandos se ejecutan en idle. Un `prompt` con `/name` durante un
  run en streaming sigue rechazándose como antes; no se encola un comando.
- Los comandos de extensión no pueden llamar `tau_extension_context_update()`.
- Lua no tiene cuotas de CPU/memoria todavía.
- No hay MCP, TypeScript/JavaScript, QuickJS ni bundles npm.
