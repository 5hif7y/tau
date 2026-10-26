# Resumen 21 - Project trust y overrides de la CLI

Fecha: 2026-10-25

## Objetivo

Implementar la decisión de confianza por proyecto que `pi` usa para habilitar
settings y recursos locales, adaptada al modo non-interactive de `tau`. La
decisión se puede fijar por corrida con `--approve`/`-a` o
`--no-approve`/`-na`, leer del store `<agent_dir>/trust.json` o resolver con
la setting global `defaultProjectTrust`.

## Implementación

- `src/coding/trust.[ch]`:
  - `tau_project_trust_required` detecta recursos de proyecto que `pi` marca
    como trust-requiring: `.pi/settings.json`, `.pi/mcp.json`,
    `.pi/extensions`, `.pi/skills`, `.pi/prompts`, `.pi/themes`,
    `.pi/SYSTEM.md` y `.pi/APPEND_SYSTEM.md`.
  - `tau_trust_store_get` lee `<agent_dir>/trust.json`, valida que sea un
    objeto con valores `true`/`false`/`null` y busca la decisión más cercana
    subiendo por los ancestros del cwd. Las entradas `null` se ignoran.
  - `tau_project_trust_resolve` aplica la precedencia: override de CLI,
    proyecto sin recursos (trusted), store, `defaultProjectTrust`.
- `src/platform/path.[ch]`: `tau_path_canonical` resuelve symlinks con
  `realpath` y cae a normalización léxica cuando el path no existe.
- `src/coding/settings.[ch]`:
  - Nuevo campo `default_project_trust` con valores `ask`, `always` y `never`.
  - `defaultProjectTrust` se lee sólo de la capa global, igual que `pi`.
  - `tau_settings_load_trusted` carga siempre settings globales y carga
    `.pi/settings.json` sólo cuando `project_trusted` es true. La API anterior
    `tau_settings_load` queda como wrapper trusted.
- Loaders con variantes trust-aware:
  - `tau_skills_load_trusted` omite `.pi/skills` cuando el proyecto no es
    trusted; el directorio global y las rutas explícitas siguen cargando.
  - `tau_prompt_templates_load_trusted` omite `.pi/prompts` en el mismo caso.
  - `tau_prompt_file_load_trusted` omite `.pi/SYSTEM.md` y
    `.pi/APPEND_SYSTEM.md` cuando no hay trust.
  - Las APIs anteriores conservan el comportamiento trusted para no romper
    usuarios embebidos.
- `src/cli/main.c`:
  - Nuevos flags `--approve`/`-a` y `--no-approve`/`-na`; el último gana si se
    repiten.
  - La CLI carga primero settings globales, resuelve trust y, si corresponde,
    recarga settings con la capa de proyecto.
  - Skills, prompt templates y system prompts de proyecto usan las variantes
    trusted.
- `AGENTS.md`/`CLAUDE.md` se cargan siempre, como en `pi`; el trust no los
  bloquea. Las rutas explícitas `--skill` y `--prompt-template` tampoco se
  bloquean.

## Semántica

- `--approve`/`--no-approve` son overrides por corrida y no escriben el store.
- Sin override, si el proyecto no tiene recursos trust-requiring, se considera
  trusted sin consultar el store.
- Si hay recursos, se consulta primero la decisión guardada más cercana. Si no
  hay decisión, `always` habilita, `never` bloquea y `ask` bloquea porque el
  modo non-interactive no tiene UI para preguntar.
- Un `trust.json` inválido es un error fatal de configuración.
- El store es de sólo lectura en este modo. La escritura queda para una futura
  TUI o una API interactiva.
- El detector cubre las entradas de `.pi` que `pi` considera trust-requiring,
  aunque `tau` todavía no cargue `mcp.json`, extensions ni themes.

## Tests

- `test/test_trust.c` (134 checks): detección de recursos, lectura del store,
  ancestros, entradas `null`, JSON inválido y precedencia de resolución.
- `test/test_settings.c` (87 checks): `defaultProjectTrust` global, ignorancia
  de la clave en settings de proyecto y carga untrusted.
- `test/test_skills.c` (205 checks) y `test/test_prompts.c` (154 checks):
  variantes trusted, recursos globales y rutas explícitas.
- `test/test_resources.c` (100 checks): `SYSTEM.md` global vs. de proyecto.
- `test/test_path.c` (52 checks): canonicalización con `..`.
- `test/cli_trust.sh`: store true/false, overrides largos y cortos, last-wins,
  `defaultProjectTrust` y store inválido.
- Suite completa: 58 tests CTest (39 unitarios + 19 CLI), verdes en Debug GCC,
  Release GCC, Debug Clang, GCC ASan/UBSan+LSan y Clang ASan/UBSan+LSan.

## Archivos

- `src/coding/trust.c`, `src/coding/trust.h`
- `src/coding/settings.c`, `src/coding/settings.h`
- `src/coding/skills.c`, `src/coding/skills.h`
- `src/coding/prompts.c`, `src/coding/prompts.h`
- `src/coding/resources.c`, `src/coding/resources.h`
- `src/platform/path.h`, `src/platform/posix/path.c`
- `src/cli/main.c`
- `test/test_trust.c`, `test/cli_trust.sh`
- `test/test_settings.c`, `test/test_skills.c`, `test/test_prompts.c`,
  `test/test_resources.c`, `test/test_path.c`
- `test/cli_settings.sh`, `test/cli_prompts.sh`, `test/cli_skills.sh`
- `CMakeLists.txt`, `test/CMakeLists.txt`
- `README.md`, `PLAN-1.md`, `docs/PORT-PLAN.md`

## Siguiente

Compactación manual (`/compact` o equivalente no interactivo) y luego RPC/API C.
