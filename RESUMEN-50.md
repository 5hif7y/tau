# RESUMEN-50 - MCP non-interactive y cierre de M8

Fecha: 2026-11-04
Estado: implementado, publicado y verificado en CI (`6a30ac8`).

## Objetivo

Completar el follow-up non-interactive de M8 con un cliente MCP compatible con
la configuración de pi: transporte stdio, transporte HTTP streamable, tools y
resources expuestos al agente, configuración global/proyecto, tests offline y
soporte tanto en CLI como en la API C embebida. Sin TypeScript, JavaScript,
QuickJS, npm, OAuth, `tool_search` ni codemode.

## Implementación

### Módulo MCP

- `src/mcp/mcp.c` y `src/mcp/mcp.h` forman parte de `tau_core`.
- Gestor opaco `tau_mcp_manager` que carga configuración, conecta servidores,
  lista tools/resources, adapta las tools al agente y libera procesos/sesiones.
- Cliente JSON-RPC sin dependencias nuevas; usa `yyjson` para el payload.
- Inicialización con `initialize`, `notifications/initialized` y la versión de
  protocolo soportada. La respuesta de `initialize` determina si el servidor
  anuncia `tools` y/o `resources`.
- Paginación mediante `nextCursor` en `tools/list`, `resources/list` y
  `resources/templates/list`, con un límite de páginas para evitar bucles.

### Configuración

- `mcpServers` compatible con pi. Campos por servidor: `command`, `args`,
  `env`, `cwd`, `url`, `headers`, `type`, `enabled`, `exposure`,
  `toolExposure`, `timeout` y `description`.
- Archivo global `$TAU_CODING_AGENT_DIR/mcp.json`, con fallback a
  `$PI_CODING_AGENT_DIR/mcp.json` y por defecto `~/.pi/agent/mcp.json`.
- `<cwd>/.pi/mcp.json` se carga sólo con project trust. El merge es superficial
  global→proyecto: un campo presente en proyecto reemplaza el global y los
  campos omitidos conservan el valor global.
- `type` acepta `stdio`, `http` y `streamable-http`; `sse` se rechaza de forma
  explícita porque no se implementa el transporte legacy.
- Expansión en `env` y `headers`: `${NAME}`, `$NAME`, `$$` para un `$` literal
  y `!command` para stdout del comando (sin newlines finales). Una variable
  ausente, un comando fallido o un valor de header con CR/LF hace que ese
  servidor quede no disponible con un warning.
- Los nombres de servidor se validan y no pueden compartir el mismo namespace
  saneado.

### Transportes

- **stdio:** `fork`/`execvp` con pipes dedicados, `setpgid`, entorno construido
  a partir de `environ` más `env`, `cwd` opcional, lectura/escritura con
  `poll`, buffer de líneas acotado, cierre ordenado y terminación por grupo de
  procesos (`SIGTERM`, luego `SIGKILL`) al liberar el gestor.
- **HTTP streamable:** POST JSON con `curl` multi, timeout de conexión/request,
  cabeceras del usuario, `Mcp-Session-Id` persistente, aceptación de respuestas
  JSON y SSE, extracción de la respuesta JSON-RPC por `id`, cierre de sesión
  con DELETE y liberación completa de scheduler/cliente por petición.

### Tools y resources

- Nombres `mcp__<server>__<tool>`; los caracteres fuera de `[A-Za-z0-9_]` se
  convierten en `_`, el nombre se limita a 64 caracteres y las colisiones o
  truncados usan un sufijo derivado de SHA-256.
- `exposure` y `toolExposure` aceptan `direct`, `hidden`, `deferred` y
  `codemode`; `hidden` se omite y el resto se expone como `direct`, ya que no
  hay codemode ni tool_search. Los patrones con `*` están soportados y una
  coincidencia exacta tiene prioridad.
- Los resultados MCP se convierten a partes ordenadas de texto/imagen; el texto
  estructurado se serializa a JSON; `isError` produce un resultado con
  `is_error`; los fallos de transporte/JSON-RPC devuelven error.
- Si al menos un servidor conectado anuncia `resources`, se añaden
  `list_mcp_resources`, `list_mcp_resource_templates` y
  `read_mcp_resource`. La salida de listados es JSON; `read_mcp_resource`
  devuelve texto e imágenes con etiquetas de URI cuando hay varios bloques.

### CLI y API C

- `src/cli/main.c`: flag `--no-mcp`; la carga ocurre después de resolver
  project trust; `--no-tools` también omite MCP. Las tools MCP se añaden a la
  lista dinámica y participan en `--tools`/`--exclude-tools`; los fallos de
  conexión son warnings, no fatales. El orden de limpieza es agente → tools →
  gestor MCP.
- `src/api/client.c` e `include/tau/client.h`: `tau_client_config` gana
  `mcp_config_path`. La API C no carga settings ni trust implícitamente; MCP
  sólo se activa con una ruta explícita. El cliente posee la lista dinámica de
  tools y el gestor MCP.

## Tests

- `test/support/mcp_stdio_server.c`: fixture stdio con tools, resources,
  paginación, errores MCP, imágenes, texto estructurado, cwd/env, nombres
  impares y schema inválido; flags `MCP_FIXTURE_*` para aislar escenarios.
- `test/support/test_server.c` y `.h`: captura de cabeceras de la última
  petición para verificar sesión, auth y cabeceras expandidas.
- `test/test_mcp.c` (156 checks): parse/merge/trust, archivo vacío, schema
  inválido, header con newline, tools ocultas, conflictos de namespace,
  sanitización/colisión de nombres, stdio (tools/resources/imágenes/JSON
  estructurado/errores), cwd/env, `${ENV}`, `!cmd`, HTTP JSON/SSE con sesión y
  cabeceras, y ejecución MCP desde un provider personalizado de la API C.
- `test/cli_mcp.sh`: un servidor MCP configurado arranca, `--no-mcp` lo omite y
  un `mcp.json` inválido falla.
- El directorio temporal del test se canonicaliza con `tau_path_canonical`, de
  modo que la comparación de `cwd` funciona cuando macOS resuelve `/tmp` a
  `/private/tmp`.

## Verificación

- Debug GCC: 83/83 tests, incluidos `test_mcp` y `cli_mcp`.
- Release GCC: 83/83.
- Clang ASan/UBSan+LSan (`ASAN_OPTIONS=detect_leaks=1`): 83/83.
- `TAU_WITH_LUA=OFF`: 80/80; MCP no depende de Lua.
- `git diff --check` limpio.
- Los seis jobs de CI pasan para `6a30ac8`: Linux gcc/clang Debug, Linux
  gcc/clang Release, Linux clang ASan/UBSan y macOS clang.

## Límites aceptados

- Sin OAuth, `tool_search` ni codemode. El transporte MCP legacy `sse` se
  rechaza; sólo se implementa streamable HTTP.
- Los fallos de configuración/conexión de un servidor se reportan como warning
  y el resto de la sesión continúa.
- La API C embebida sólo usa MCP con `mcp_config_path`; no descubre settings,
  trust ni archivos globales por su cuenta.
- La UI interactiva/TUI sigue fuera del alcance non-interactive.

## Archivos principales

- `src/mcp/mcp.c`, `src/mcp/mcp.h`
- `src/cli/main.c`, `src/api/client.c`, `include/tau/client.h`
- `CMakeLists.txt`, `test/CMakeLists.txt`
- `test/test_mcp.c`, `test/cli_mcp.sh`
- `test/support/mcp_stdio_server.c`, `test/support/test_server.c`,
  `test/support/test_server.h`
- `TODO.md`, `PLAN-1.md`, `docs/PORT-PLAN.md`, `README.md`

## Publicación

Commit: `6a30ac8` (incluye `d7bb49f` y el fix de canonicalización de `/tmp` en
macOS).
CI: verde en los seis jobs (Linux gcc/clang Debug y Release, Linux clang
ASan/UBSan y macOS clang), run `41800781643`.
