# RESUMEN-18 - M4: prompt templates

Fecha: 2026-10-25
Estado: M4 en progreso. Continúa `RESUMEN-17.md` (compactación automática).

## Implementado

- `src/coding/prompts.[ch]`:
  - Descubrimiento no recursivo de `*.md` en `<agent_dir>/prompts` y
    `<cwd>/.pi/prompts`, más archivos o directorios explícitos.
  - Parseo de frontmatter mínimo: `description` y `argument-hint` como pares
    `clave: valor`, con comillas simples/dobles. Si falta la descripción, se
    usa la primera línea no vacía del cuerpo (truncada a 60 caracteres).
  - Normalización de BOM UTF-8 y CRLF antes de parsear.
  - Parseo de argumentos estilo shell: comillas simples/dobles y argumentos
    vacíos (`""`, `''`).
  - Sustitución de `$1`, `$2`, ..., `$@`, `$ARGUMENTS`, `${N:-default}`,
    `${@:-default}`, `${ARGUMENTS:-default}`, `${@:N}` y `${@:N:L}`. Los
    valores sustituidos no se vuelven a expandir.
  - `tau_prompt_expand` sólo expande un prompt que empieza con `/name`; si no
    hay template, deja el texto original.
- `src/cli/main.c`:
  - `--prompt-template <path>` repetible para archivos o directorios.
  - `--no-prompt-templates`/`-np` desactiva el descubrimiento por defecto,
    pero mantiene los paths explícitos.
  - La expansión ocurre antes de crear la sesión y de invocar al agente, así
    que la sesión JSONL guarda el prompt expandido. Funciona en modo texto y
    JSON.
  - El primer template con el mismo nombre gana (global antes que proyecto,
    proyecto antes que explícitos posteriores).

## Tests

- `test_prompts`: 123 checks. Carga global/proyecto/explícitos, directorios no
  recursivos, frontmatter, BOM/CRLF, descripción de fallback, duplicados,
  archivos no `.md`, expansión con comillas, defaults, slices y ausencia de
  recursión en la sustitución.
- `test/cli_prompts.sh`: expansión global y de proyecto, `-np` y
  `--no-prompt-templates`, template explícito, directorio explícito, múltiples
  `--prompt-template`, comando desconocido y modo JSON.
- Matriz: 53/53 CTest en Debug GCC, Release GCC, Debug Clang, Clang
  ASan/UBSan+LSan y GCC ASan/UBSan+LSan.

## Divergencias

- El frontmatter no es YAML completo: sólo se leen `description` y
  `argument-hint` con valores de una línea.
- No se implementa la clave `prompts` de settings; el descubrimiento usa los
  directorios por defecto y los flags de CLI.
- Los templates se expanden desde la CLI (`/name args`); no hay anuncio de
  comandos ni autocompletado interactivo.

## Pendiente

- Usage/costos agregados, cache stats, skills, project trust y compactación
  manual.
- RPC y API C estable (M5).
