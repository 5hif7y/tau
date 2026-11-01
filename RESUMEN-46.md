# RESUMEN-46 - Host de extensiones C/Lua (primera rebanada de M8)

Fecha: 2026-11-01
Estado: implementado, publicado en `ad97d38` y verificado en CI Linux/macOS
(los seis jobs están verdes).

## Objetivo

Arrancar M8 con un host de extensiones embebible, sin JavaScript/TypeScript ni
QuickJS:

- ABI C versionada para extensiones nativas.
- Lua 5.4 opcional en el build (`TAU_WITH_LUA=OFF` mantiene el core sin Lua).
- Tools de extensión integradas en el agente y en la CLI non-interactive.
- Carga dinámica en Linux/macOS y registro estático para embedded.

## ABI pública

Nuevo `include/tau/extension.h`, incluido desde `<tau/tau.h>`:

- `TAU_EXTENSION_ABI_VERSION 1`.
- `tau_extension_host`, `tau_extension_tool`, `tau_extension_context`,
  `tau_extension_result`.
- `tau_extension_host_new/free`, `load`, `load_c`, `load_lua`,
  `register_tool`, `tool_count`, `tool_at`, `cwd`.
- Helpers de contexto: `cwd`, `aborted`, `update`.
- Helpers de resultado: `set_text`, `append_text`, `set_error`,
  `set_details_json`, `set_terminate`.

Un `.so`/`.dylib` exporta:

```c
int tau_extension_init(tau_extension_host *host, tau_error *error);
void tau_extension_shutdown(void); /* opcional */
```

El host copia nombre, descripción y schema de cada tool. Los callbacks de tool
son síncronos y corren en el hilo del agente; `tau_extension_context_update()`
emite un evento de progreso sólo durante la ejecución.

## Host interno

`src/ext/extension.c`:

- Registro con validación de ABI, nombre, schema y callback.
- Detección de nombres duplicados, incluidas colisiones con tools built-in
  cuando se anexan al agente.
- `dlopen`/`dlsym` con `RTLD_NOW | RTLD_LOCAL` en Linux/macOS; `dlclose` al
  liberar el host.
- Rollback de tools registradas si falla el `init`.
- Shutdown en orden inverso al liberar.
- Adaptador de `tau_extension_tool` a `tau_agent_tool`; las tools de extensión
  heredan el modo de ejecución del agente y son síncronas.

`src/ext/lua_host.c`:

- Requiere Lua 5.4 exacta (`find_package(Lua 5.4 EXACT)`).
- El script devuelve `{ name, version, tools = { ... } }`; cada tool declara
  `name`, `parameters` y `execute`.
- `execute` recibe `{ arguments_json, cwd }` y puede devolver un string o una
  tabla con `text`, `error`, `details_json` y `terminate`.
- Sandbox básico: elimina `io`, `os`, `package`, `debug`, `dofile`,
  `loadfile` y `require`.
- Si Lua no está disponible, `tau_extension_host_load_lua()` devuelve
  `TAU_STATUS_UNSUPPORTED`.

## CLI

- `--extension <path>` repetible; `.lua` usa el host Lua y el resto usa
  `dlopen`.
- El array de tools de la CLI pasó de tamaño fijo a dinámico: 7 built-in más
  las tools de extensión.
- `--tools`, `--exclude-tools` y `--no-tools` también se aplican a las tools de
  extensión.
- El host de extensiones vive hasta después de `tau_agent_free()`; las tools
  del agente copian sus metadatos.

## CMake

- Nueva librería estática `tau_ext` (`src/ext/extension.c`,
  `src/ext/lua_host.c`), separada de `tau_core`.
- Opción `TAU_WITH_LUA` (ON por defecto). Si Lua 5.4 no aparece, se compila el
  stub sin Lua.
- `tau` enlaza `tau_ext` y activa `ENABLE_EXPORTS` para que un `.so` pueda
  resolver los símbolos del host.
- `tau_ext` se instala con el resto de targets. El paquete exportado enlaza
  `Lua::Lua` y `tauConfig.cmake` resuelve `Threads` y, cuando aplica, Lua 5.4.
- Tests: `test_extension`, `test_lua_extension`, módulo C compartido
  `tau_test_extension.so`, `cli_lua_extension` y `cli_c_extension`. El test Lua
  se omite cuando no hay Lua. CI instala `liblua5.4-dev` en Linux y `lua@5.4`
  en macOS para cubrir también la ruta con Lua.

## Tests y verificación

- Linux GCC local (con Python y Node): 79/79 CTest.
- Linux clang ASan/UBSan+LSan local: 79/79 CTest.
- CI Linux/macOS: 78/78 CTest en los seis jobs, con Lua 5.4.6 en Linux y
  5.4.9 en macOS; `test_lua_extension`, `cli_lua_extension` y
  `cli_c_extension` pasan también en macOS.
- `TAU_WITH_LUA=OFF`: 78/78 CTest local, sin errores de enlace ni cabeceras
  Lua; `cli_lua_extension_unsupported` verifica el stub
  `TAU_STATUS_UNSUPPORTED`.
- `test_extension`: ABI, registro, rollback, colisiones, carga `.so`, shutdown y
  helpers de resultado/contexto.
- `test_lua_extension`: carga de script, tools Lua, errores, `details_json` y
  sandbox.
- `cli_lua_extension` y `cli_c_extension`: carga real desde la CLI con el
  provider `faux`.
- Instalación/export probada con un consumidor `find_package(tau)` y
  `tau::tau_ext`, con y sin Lua.

## Límites aceptados

- Lua no tiene cuotas de CPU/memoria todavía.
- Sólo se exponen tools, no comandos de extensión ni `extension_ui_*`.
- El host Lua es single-thread; las tools corren serializadas en el hilo del
  agente.
- MCP y codemode quedan pendientes dentro de M8.
- No hay compatibilidad con extensiones TypeScript/JavaScript.

## Archivos principales

- `include/tau/extension.h`
- `src/ext/extension.h`
- `src/ext/extension.c`
- `src/ext/lua_host.c`
- `src/cli/main.c`
- `CMakeLists.txt`
- `test/CMakeLists.txt`
- `test/test_extension.c`
- `test/test_lua_extension.c`
- `test/fixtures/extensions/sample.lua`
- `test/fixtures/extensions/sample_c.c`
- `examples/echo.lua`
- `.github/workflows/ci.yml`

## Siguiente

1. Exponer `extension_ui_*` y comandos de extensión.
2. Añadir MCP stdio/HTTP.
3. Evaluar límites y sandbox reforzado de Lua para codemode.
