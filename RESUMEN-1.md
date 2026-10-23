# RESUMEN-1 - Trabajo realizado

Fecha: 2026-10-23
Repositorio: `/home/shifty/AI-DEV/pi-port/tau`
Referencia de origen: `/home/shifty/AI-DEV/pi-port/pi` (commit `42cb822f1`)

## 1. Pedido original

1. Leer `CLAUDE.md`.
2. Portear `pi` a C99 en el repo `tau`.
3. Primero entregar un plan de port.
4. Reducir el alcance inicial a non-interactive.
5. Implementar el esqueleto CMake, core mínimo, CI y tests (M0).

La ambigüedad inicial era "C98"; se aclaró con el usuario: el target es
**C99**.

`CLAUDE.md` pide usar Graphify antes de explorar código. No hay servidor
Graphify/MCP disponible en este entorno, así que se usó el fallback permitido:
inspección directa con `rg`, `find`, `wc`, lectura de docs y código fuente.

## 2. Decisiones tomadas

- Target: **C99 + POSIX.1-2008**, Linux primero, macOS compilando.
- Alcance inicial: **non-interactive** (`--print`, `--mode json`, RPC, API C).
  La TUI (M6) queda diferida.
- Arquitectura: reactor `poll` + `libcurl` multi, máquinas de estado, streams
  con backpressure, errores como valor, arena por request.
- Dependencias: `libcurl` del sistema; `yyjson` y `utf8proc` vendorizados.
- Sin C11 (`stdatomic.h`, `threads.h`): C99 estricto.
- `pi` es mucho más grande que el núcleo necesario: `durable`, `chord`, `env`,
  `evals`, `telemetry` quedan fuera del alcance inicial.
- No se commiteó nada (regla de `AGENTS.md`: solo con pedido explícito).

## 3. Documentación creada

- `README.md`: estado, build, layout, alcance.
- `docs/PORT-PLAN.md`: plan completo M0-M9, compatibilidad, arquitectura,
  verificación, riesgos y decisiones abiertas.
- `AGENTS.md`: reglas de C99/POSIX, estilo, ownership, tests, terceros y git.
- `PLAN-1.md`: plan operativo inmediato para M1 y hoja de ruta posterior.
- `RESUMEN-1.md`: este documento.
- `third_party/README.md`: versiones, URLs, SHA-256 y licencias.

En `docs/PORT-PLAN.md` quedó registrado:

- Alcance inicial non-interactive (M0-M5).
- M6 (TUI) marcado como DIFERIDO.
- M0 marcado como COMPLETADO 2026-10-23.
- El writer de JSON propio se pospone a M4; hasta entonces se usa yyjson.

## 4. Implementación M0

### Core (`src/core/`)

- `err.[ch]`: códigos `tau_err_code`, `tau_err` con dominio y mensaje,
  `tau_err_set`, `tau_err_set_errno`, nombres.
- `str.[ch]`: string dinámico con `len/cap`, append, appendf, reserve, set,
  cstr con NUL garantizado.
- `buf.[ch]`: buffer de bytes con append, reserve y consume.
- `vec.[ch]`: vector dinámico con tamaño de elemento, push/at/clear/reserve.
- `map.[ch]`: hash map de claves string, FNV-1a, open addressing con
  tombstones, rehash, copia de claves, no es dueño de los valores.
- `arena.[ch]`: allocator por bloques con alineación de 16 bytes, reset y
  `tau_arena_strdup`.
- `log.[ch]`: niveles error/warn/info/debug/trace/off, parseo y `TAU_LOG`.
- `json.[ch]`: wrapper de yyjson (parse, get por clave, array len, write,
  roundtrip). Requiere `tau_json_init` o `= {0}`.
- `utf8.[ch]`: validación, conteo de codepoints y decode con utf8proc.

### Platform (`src/platform/`)

- `time.h` + `posix/time.c`: `tau_now_ms`, `tau_now_us`, `tau_sleep_ms`
  (`clock_gettime`/`nanosleep`).
- `fs.h` + `posix/fs.c`: read/write file, exists, is_dir, mkdir_p,
  remove_file, temp_dir (`mkdtemp`).
- `path.h` + `posix/path.c`: normalize, join, dirname, basename, is_absolute,
  home, expand_tilde.
- `proc.h` + `posix/proc.c`: pid, cwd, exe (`/proc/self/exe` en Linux,
  `_NSGetExecutablePath` en macOS).

### CLI (`src/cli/main.c`)

- `tau --version` → `tau 0.1.0`.
- `tau --help` / `-h` → usage, exit 0.
- Flag desconocido → usage a stderr, exit 2.

### Terceros

- `yyjson 0.10.0` (`yyjson.c`, `yyjson.h`, licencia MIT).
- `utf8proc 2.9.0` (`utf8proc.c`, `utf8proc.h`, `utf8proc_data.c`, licencia
  MIT).
- Hashes de archivos tarball en `third_party/README.md`.

### Build y CI

- `CMakeLists.txt`: C99, `_POSIX_C_SOURCE=200809L`, warnings estrictos,
  `TAU_SANITIZE`, `TAU_WERROR`, targets `tau_core`, `tau`, `tau_yyjson`,
  `tau_utf8proc`, `tau_test`.
- `test/CMakeLists.txt`: descubre `test_*.c` por glob, registra CTest, tests de
  CLI (`version`, `help`, flag desconocido).
- `.github/workflows/ci.yml`: Linux gcc/clang Debug/Release, macOS clang,
  ASan/UBSan con LeakSanitizer.
- `.gitignore`: builds, objetos, binarios.

### Tests

12 suites unitarias:

1. `test_err`
2. `test_str`
3. `test_buf`
4. `test_vec`
5. `test_map`
6. `test_arena`
7. `test_json`
8. `test_utf8`
9. `test_path`
10. `test_fs`
11. `test_proc`
12. `test_log`

Más 3 tests de CLI: `cli_version`, `cli_help`, `cli_unknown`.
Total: **15 tests CTest**.

## 5. Verificación

Comandos ejecutados:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j4
ctest --test-dir build --output-on-failure

cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j4
ctest --test-dir build-release --output-on-failure

CC=clang cmake -S . -B build-clang -DCMAKE_BUILD_TYPE=Debug
cmake --build build-clang -j4
ctest --test-dir build-clang --output-on-failure

cmake -S . -B build-san -DCMAKE_BUILD_TYPE=Debug -DTAU_SANITIZE=ON -DCMAKE_C_COMPILER=clang
cmake --build build-san -j4
ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1 \
ctest --test-dir build-san --output-on-failure
```

Resultados:

- Debug GCC: 15/15.
- Release GCC: 15/15.
- Debug Clang: 15/15.
- ASan/UBSan/LSan: 15/15.
- `tau --version` y `--help` correctos; flag desconocido exit 2.

## 6. Incidentes corregidos

- `yyjson_read_opts` recibe `char *` no const. Se resolvió con un helper de
  unión (`json_readable_input`) para evitar `-Wcast-qual`; nunca se usa
  `YYJSON_READ_INSITU`.
- `tau_json_parse` libera el documento previo. Eso expuso que `tau_json`
  debía inicializarse; se agregó `tau_json_init` y los tests usan
  inicialización explícita. Antes hubo un SEGFAULT en `test_json` por una
  variable sin inicializar, ya corregido y verificado con ASan.
- `tau_str_appendf` ahora valida overflow de `len + needed`.

## 7. Estado del repositorio

- `tau` no tiene commits todavía (`main` vacío).
- Todo el contenido está sin trackear.
- Los directorios `build/`, `build-release/`, `build-clang/`, `build-san/`
  están ignorados por `.gitignore`.
- No se hizo `git add` ni commit.

## 8. Pendiente

- **M1**: reactor `poll`, `tau_stream`, HTTP con `libcurl` multi, parser SSE,
  servidor local de test y fixtures.
- Luego M2-M5 según `docs/PORT-PLAN.md` y `PLAN-1.md`.

Para retomar: leer `PLAN-1.md` (acciones) y `AGENTS.md` (reglas). El plan de
largo plazo está en `docs/PORT-PLAN.md`.
