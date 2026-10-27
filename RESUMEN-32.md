# Resumen 32 - Verificación de macOS y paths RPC canónicos

Fecha: 2026-10-27

## Objetivo

Cerrar la verificación de compilación y suite en macOS con Clang. El trabajo
local no dispone de macOS, así que la verificación se hizo en GitHub Actions y
se corrigieron los dos fallos que aparecieron allí.

## Cambios

- `CMakeLists.txt`: en Apple, `tau_warnings` define `_DARWIN_C_SOURCE` además de
  `_POSIX_C_SOURCE=200809L`. macOS oculta `mkdtemp()` y otras extensiones Darwin
  detrás de ese macro aunque se solicite POSIX.1-2008; sin él fallaba la
  compilación de `src/platform/posix/fs.c` y de `test/test_embedded.c`.
- `test/cli_rpc.sh`: el directorio temporal se canonicaliza con
  `cd "$tmp" && pwd -P`. En macOS `/var` es un symlink a `/private/var`; el
  proceso RPC reporta el cwd físico, mientras que `mktemp -d` devolvía la ruta
  con el symlink. La comparación de la ruta de `export_html` fallaba sólo por
  esa diferencia.
- `test/cli_rpc.sh` sigue usando rutas explícitas en todas las aserciones; el
  cambio sólo normaliza la raíz temporal, no relaja la comparación.

## Verificación

- CI `40476134416` (`test: canonicalize RPC temporary paths on macOS`) pasa en
  sus seis jobs: macOS clang, Linux gcc Debug/Release, Linux clang
  Debug/Release y Linux clang ASan/UBSan.
- macOS clang ejecuta los 63 tests, incluido `cli_rpc` y el test opcional
  `cli_rpc_python`.
- En local, `ctest -R '^cli_rpc$'` pasa en `build`, `build-release`,
  `build-clang`, `build-san` y `build-clang-san`.
- No cambia el comportamiento en Linux: `_DARWIN_C_SOURCE` sólo se define
  cuando `APPLE` es verdadero.

## Límites

- La verificación macOS depende de GitHub Actions; no se ejecutó localmente.
- Los fallos corregidos eran de compilación y del propio test, no del protocolo
  RPC ni de la API C.

## Próximos pasos

1. Concurrencia real de `steer`/`follow_up`/`abort` y política explícita de
   backpressure RPC.
2. Paridad opcional de `bashExecution`/`bash_execution_update`/abort real.
3. Paridad opcional de HTML (template, temas, Markdown, renderers).
