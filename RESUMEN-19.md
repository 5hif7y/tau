# RESUMEN-19 - M4: skills

Fecha: 2026-10-25
Estado: M4 en progreso. Continúa `RESUMEN-18.md` (prompt templates).

## Implementado

- `src/coding/skills.[ch]`:
  - Descubrimiento en `<agent_dir>/skills` y `<cwd>/.pi/skills`, más archivos
    o directorios explícitos.
  - Un directorio con `SKILL.md` es raíz de skill y no se recorre más. Si no
    lo tiene, se cargan los `*.md` directos y se recorren los subdirectorios
    (sin entrar en directorios ocultos ni `node_modules`).
  - Frontmatter mínimo: `name`, `description` y
    `disable-model-invocation`. El nombre cae al nombre del directorio padre.
    La descripción es obligatoria.
  - Normalización de BOM UTF-8 y CRLF.
  - Deduplicación por nombre: gana la primera skill (global, luego proyecto,
    luego paths explícitos).
  - `disable-model-invocation: true` oculta la skill del system prompt pero
    permite invocarla con `/skill:name`.
- System prompt:
  - Sección `<skills>` con `<available_skills>`, nombre, descripción y
    location.
  - Sólo se agrega si hay una tool `read` o `bash` disponible (o un lector
    indirecto). Se escapa XML en nombre, descripción y location.
- Expansión `/skill:name args`:
  - Lee el archivo en el momento de la invocación, quita el frontmatter y
    envuelve el cuerpo en
    `<skill name="..." location="...">...\nReferences are relative to ...\n\n<body>\n</skill>`.
  - Los argumentos opcionales se recortan y se agregan después del bloque.
  - Si la skill no existe, el texto queda intacto.
- `src/cli/main.c`:
  - `--skill <path>` repetible para archivos o directorios.
  - `--no-skills`/`-ns` desactiva el descubrimiento por defecto, pero mantiene
    los paths explícitos.
  - La expansión de skills ocurre antes de la de prompt templates, igual que
    en `pi`.

## Tests

- `test_skills`: 174 checks. Cubre `SKILL.md`, `*.md` directos, recursión,
  directorios ocultos, `node_modules`, duplicados, frontmatter, BOM/CRLF,
  `disable-model-invocation`, formato XML, selección de lector y expansión con
  argumentos.
- `test/cli_skills.sh`: skills globales y de proyecto, `-ns` y
  `--no-skills`, skill explícita (archivo y directorio), múltiples `--skill`,
  skill oculta invocable, comando desconocido y modo JSON.
- `test_resources` ahora verifica la sección `<skills>` en el system prompt
  (94 checks).
- Matriz: 55/55 CTest en Debug GCC, Release GCC, Debug Clang, Clang
  ASan/UBSan+LSan y GCC ASan/UBSan+LSan.

## Divergencias

- No se leen `.gitignore`, `.ignore` ni `.fdignore` durante el descubrimiento.
- No se emiten diagnósticos de validación de nombre/descripción; las skills se
  cargan igual que en `pi` salvo que falta la descripción.
- No se implementa la clave `skills` de settings; se usan los directorios por
  defecto y `--skill`.
- Los `*.md` directos requieren `description`; no se cargan como skills
  implícitas sin metadatos.
- La deduplicación es por nombre, no por `realpath`; un mismo archivo enlazado
  con otro nombre de directorio padre podría cargarse dos veces.
- El bloque de expansión escapa XML en nombre y location; `pi` los inserta
  sin escapar.
- Un error de E/S al leer una skill es fatal, tanto durante el descubrimiento
  como al expandir; `pi` emite un diagnóstico y continúa con el texto original.

## Pendiente

- Usage/costos agregados, cache stats, project trust y compactación manual.
- RPC y API C estable (M5).
