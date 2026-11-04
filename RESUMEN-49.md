# RESUMEN-49 - Aislamiento de Lua (cuarta rebanada de M8)

Fecha: 2026-11-04
Estado: implementado, publicado y verificado en CI (`d1c1dfb`).

## Objetivo

Cerrar el follow-up non-interactive de M8 para Lua: cuotas de CPU y memoria,
sandbox más estricto y protección contra scripts que intenten consumir recursos
sin límite o escapar de las cuotas. C y Lua siguen siendo los únicos lenguajes
de extensión; no se añade TypeScript, JavaScript, QuickJS ni npm.

## ABI pública

Añadido a `include/tau/extension.h`:

- `TAU_EXTENSION_LUA_LIMITS_ABI_VERSION` (1).
- `TAU_EXTENSION_LUA_DEFAULT_MEMORY_LIMIT` (64 MiB).
- `TAU_EXTENSION_LUA_DEFAULT_INSTRUCTION_LIMIT` (50 millones de instrucciones).
- `tau_extension_lua_limits` con `abi_version`, `memory_limit_bytes` e
  `instruction_limit`.
- `tau_extension_host_set_lua_limits()`.

El setter afecta a los estados Lua creados después de la llamada. Pasar `NULL`
restaura los defaults; un campo en cero también selecciona su default. Una
versión de ABI desconocida o un límite de memoria que no cabe en `size_t`
devuelve `TAU_STATUS_INVALID`. Los estados ya cargados conservan sus límites.

## Implementación

`src/ext/lua_host.c`:

- Cada estado Lua usa `lua_newstate()` con un allocator propio que contabiliza
  el heap y rechaza asignaciones por encima del límite. El allocator se activa
  después de abrir las librerías estándar, así que un límite demasiado bajo
  falla con un error de cuota en vez de provocar un panic de Lua.
- La cuota de CPU usa un hook `LUA_MASKCOUNT` con pasos de 1000 instrucciones.
  Se reinicia antes de cargar el script y antes de cada tool/comando. Al
  agotarse pasa a comprobar cada instrucción.
- Los errores de CPU usan un objeto centinela que no puede falsificar el
  script. Los wrappers de `pcall`/`xpcall` lo relanzan, de modo que un script no
  puede capturarlo y seguir ejecutando.
- La cuota de memoria se aplica durante la carga (`luaL_loadfile` y ejecución
  del chunk) y durante cada callback. Si el script captura un error de memoria,
  el host igualmente devuelve el error de cuota al terminar.
- Las llamadas al script se hacen a través de un callback C protegido, para que
  la construcción de la tabla de argumentos y `args.ui` también quede dentro
  de `lua_pcall`.
- El sandbox elimina `io`, `os`, `package`, `debug`, `coroutine`, `dofile`,
  `loadfile`, `load` y `require`, y elimina `string.dump`. Sin `coroutine` no
  hay hilos Lua que puedan escapar del hook.
- `print` se reemplaza por una versión que escribe a stderr en vez de stdout,
  para no corromper `--print` ni el protocolo JSONL de RPC.

`src/ext/extension.c` guarda los límites por defecto del host y valida el setter
público.

## Tests

- `test/test_lua_extension.c` añade 49 checks nuevos (109 en total):
  - ABI inválida del setter.
  - Carga y ejecución con cuotas configuradas.
  - Bucle infinito en tool y comando cortado por CPU.
  - Intentos de ocultar el bucle detrás de `pcall` o `xpcall`, también cortados.
  - `string.rep` por encima de la cuota de memoria.
  - `pcall`/`xpcall` normales conservan sus retornos.
  - El estado sigue usable después de un error de cuota.
  - Carga con bucle infinito y carga con asignación excesiva.
  - Límites de memoria o CPU por debajo del baseline de carga fallan limpio.
  - `xpcall` conserva los argumentos extra y el retorno del handler.
- `test/fixtures/extensions/limits.lua`: tools de CPU, CPU con `pcall`,
  memoria, `pcall` normal y una tool sana; más un comando con CPU infinita.
- `test/fixtures/extensions/infinite_load.lua`: bucle infinito en top-level.
- `test/fixtures/extensions/memory_load.lua`: asignación excesiva en top-level.
- `test/fixtures/extensions/sample.lua`: verifica que `load`, `coroutine` y
  `string.dump` no existen y que `print` es una función del sandbox.

## Verificación

- Linux GCC Debug: 81/81 CTest con Lua, Python y Node.
- Linux GCC Release: 81/81 CTest.
- Linux clang ASan/UBSan+LSan: 81/81 CTest con
  `ASAN_OPTIONS=detect_leaks=1`.
- `TAU_WITH_LUA=OFF`: 78/78 CTest.
- `test_lua_extension`: 109 checks.
- `git diff --check` limpio.
- CI `41792880701` para `d1c1dfb`: los seis jobs verdes (Linux gcc/clang Debug
  y Release, Linux clang ASan/UBSan y macOS clang).

## Límites aceptados

- La cuota de CPU es un presupuesto de instrucciones por carga/callback, no un
  timeout de reloj. Las comprobaciones cada 1000 instrucciones pueden dejar
  pasar menos de un paso adicional; operaciones C individuales pueden consumir
  tiempo dentro de una sola instrucción, aunque la cuota de memoria acota las
  asignaciones.
- Las extensiones C nativas siguen siendo código confiable y no están
  aisladas por el sandbox/allocator de Lua.
- El host JSON-RPC fuera de proceso sigue siendo una opción futura para
  desktop; no forma parte de esta rebanada.
- No hay MCP ni codemode todavía.
