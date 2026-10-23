# Reglas del repositorio tau

## Alcance

`tau` es un port de `pi` a C99. El alcance inicial es non-interactive:
`--print`, `--mode json`, RPC y API C embebida. La TUI está diferida.

## Lenguaje y plataforma

- C99 estricto con `_POSIX_C_SOURCE=200809L`. No usar APIs C11 (`stdatomic.h`,
  `threads.h`, `_Alignof`) ni características de C++.
- Linux es el target primario. macOS se mantiene compilando. Windows no es
  objetivo hasta M9.
- POSIX (`poll`, `pthread`, `fork`, `dlopen`) se aísla en `src/platform/`.
- No agregar dependencias sin actualizar `docs/PORT-PLAN.md` y
  `third_party/README.md`.

## Estilo

- Prefijo `tau_` para todo símbolo público. Helpers internos `static`.
- Un header por módulo en el mismo directorio que el `.c`.
- Indentación con tabs. Líneas de hasta 120 columnas.
- Sin `abort()` ni `exit()` para errores de runtime. Devolver `tau_err` o
  `tau_err_code`.
- Ownership explícito: `tau_str` y `tau_buf` son dueños de su buffer; las vistas
  `(ptr, len)` no. Documentar quién libera.
- Nada de variables globales mutables, salvo el nivel de log.
- Los parsers validan tamaños y profundidad antes de reservar memoria.

## Tests

- Todo módulo nuevo lleva `test/test_<modulo>.c` y se registra solo por el glob
  de `test/CMakeLists.txt`.
- Todo bug corregido lleva un test de regresión.
- Comandos:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure
```

- Con sanitizers:

```sh
cmake -S . -B build-san -DTAU_SANITIZE=ON -DCMAKE_C_COMPILER=clang
cmake --build build-san -j
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-san --output-on-failure
```

- No dar por verificado nada que no haya pasado `ctest`.

## Terceros

- `third_party/` no se modifica. Actualizaciones: reemplazar archivos, actualizar
  versión y hash en `third_party/README.md`, correr toda la suite.
- `yyjson` y `utf8proc` se compilan como targets separados sin los warnings
  estrictos de `tau`.

## Git

- No commitear salvo que el usuario lo pida.
- Stagear rutas explícitas; nunca `git add -A` ni `git add .`.
- Mensajes: `{feat,fix,docs,test,build}: <resumen>`.
- Actualizar `docs/PORT-PLAN.md` cuando cambie el alcance o se cierre un hito.
