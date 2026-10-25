# RESUMEN-16 - M4: settings, contexto y system prompt

Fecha: 2026-10-25
Estado: M4 en progreso. Continúa `RESUMEN-15.md` (`--print` sobre el agent
loop).

## Implementado

- `src/coding/settings.[ch]`: settings por capas.
  - Global: `$TAU_CODING_AGENT_DIR/settings.json`, con
    `$PI_CODING_AGENT_DIR` como compatibilidad y `~/.pi/agent` por defecto.
  - Proyecto: `<cwd>/.pi/settings.json`, que sobreescribe la capa global.
  - Claves soportadas: `defaultProvider`, `defaultModel`,
    `defaultThinkingLevel`, `defaultTools` y
    `compaction.{enabled,reserveTokens,keepRecentTokens}`.
  - `defaultTools` acepta nombres planos y modificadores `+name`/`-name`; se
    resuelve a una lista final de nombres antes de usarse en la CLI.
- `src/coding/resources.[ch]`: contexto y system prompt.
  - Busca `AGENTS.override.md`, `AGENTS.md`, `AGENTS.MD`, `CLAUDE.md` y
    `CLAUDE.MD`, en ese orden, en el directorio del agente y en cada ancestro
    del cwd. El resultado va de la raíz hacia el cwd y deduplica rutas.
  - Carga `SYSTEM.md` y `APPEND_SYSTEM.md` desde `.pi` (proyecto) o el
    directorio del agente.
  - `--system`/`--system-prompt` acepta texto o una ruta existente;
    `--append-system-prompt` es repetible; `--no-context-files`/`-nc` desactiva
    solo `AGENTS.md`/`CLAUDE.md`.
  - El system prompt generado incluye preamble, tools, rules, addendum,
    `project_context` y cwd, con secciones XML separadas por líneas en blanco.
    Un prompt custom reemplaza el preamble y omite tools/rules, igual que `pi`.
- La CLI carga settings antes de resolver el modelo por defecto, aplica
  `defaultThinkingLevel` cuando el modelo lo soporta, usa `defaultTools` si no
  hay `--tools`, y pasa el system prompt compuesto al agente.
- `src/coding/session.c` reutiliza `tau_settings_agent_dir` en vez de duplicar
  el descubrimiento del directorio del agente.
- `src/core/json` agrega `tau_json_has_key`, acceso a strings de arrays y
  getters anidados de string/bool/int.

## Tests

- `test_settings`: 54 checks. Capas global/proyecto, merge de
  `defaultTools`, resolución de modificadores, defaults, thinking inválido y
  JSON inválido.
- `test_resources`: 92 checks. Orden y precedencia de AGENTS/CLAUDE, dedupe,
  `SYSTEM.md`/`APPEND_SYSTEM.md`, resolución de prompt inline/archivo y
  composición del system prompt.
- `test_json`: 33 checks con los nuevos getters.
- `test/cli_settings.sh`: integración de settings por defecto, contexto,
  `--no-context-files`, `--append-system-prompt`, `--system-prompt` y fallo
  ante settings inválidos.
- Matriz: 49/49 CTest en Debug GCC, Release GCC, Debug Clang, Clang
  ASan/UBSan+LSan y GCC ASan/UBSan+LSan.

## Divergencias

- No hay prompt de project trust: settings, `SYSTEM.md` y AGENTS/CLAUDE del
  proyecto se cargan sin confirmación.
- Los modificadores de `defaultTools` parten de las siete tools integradas,
  porque `tau` las habilita por defecto; `pi` parte de cuatro.
- Un `settings.json` inválido hace fallar la CLI en vez de continuar con
  defaults.

## Pendiente

- Compactación automática/manual usando los umbrales ya cargados.
- Skills, prompt templates, trust y usage/costos.
