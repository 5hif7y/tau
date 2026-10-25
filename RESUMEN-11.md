# RESUMEN-11 - M4: flags de sesión en la CLI e historial de la rama activa

Fecha: 2026-10-25
Estado: M4 en progreso. Continúa `RESUMEN-10.md` (descubrimiento de sesiones).

## Implementado

### Flags de sesión (`--mode json`)

- `--session-dir <dir>`: directorio de almacenamiento; acepta `~` y se crea con
  modo `0700`. Sin otras flags de sesión, crea una sesión nueva persistente.
- `-c`, `--continue`: abre la sesión más reciente cuyo header coincide con el
  cwd actual. Si no existe, crea una sesión nueva en el directorio.
- `--session-id <id>`: abre la sesión con ese ID exacto o la crea si falta.
- `--fork <path|id>`: abre una sesión por ruta o ID y la copia a una sesión
  nueva en el directorio, con header nuevo y `parentSession`.
- `--session <path>` conserva el comportamiento anterior de archivo explícito.
- Se rechazan combinaciones ambiguas: `--no-session` con flags de sesión,
  `--session` con las demás, `--continue` con `--session-id`/`--fork`, y
  `--session-id` con `--fork`.
- Los IDs inválidos y las fuentes de fork inexistentes salen con código 2.

### Historial de la rama activa

- `tau_session_active_messages(session, &messages, &len, err)` devuelve copias
  profundas de los mensajes del camino leaf-to-root, en orden cronológico.
- `tau_session_active_messages_free(messages, len)` libera el array y cada
  mensaje.
- El modo JSON carga en el agente solo la rama activa, no todas las entradas
  del árbol. Esto hace que `--continue` y `--fork` respeten ramas previas.
- Si el leaf apunta a una entrada inexistente o hay un parent roto/ciclo, la
  función devuelve `TAU_ERR_STATE`.

## Tests

- `test_session`: 259 checks.
  - La rama activa excluye respuestas de ramas abandonadas.
  - Fork con leaf anterior conserva solo el camino activo.
- `cli_session_flags`: prueba `--session-id`, `--continue`, `--fork` por ID y
  por ruta, `--session-dir` solo, creación con `--continue` sin sesiones,
  conflicto con `--no-session` e ID inválido.
- Total: 45/45 CTest en Debug GCC, Release GCC, Debug Clang, Clang
  ASan/UBSan+LSan y GCC ASan/UBSan+LSan.

## Pendiente

- `createBranchedSession`/clone, compactación, settings/`AGENTS.md`, y llevar
  las flags de sesión a `--print`. La migración v1/v2 quedó en
  `RESUMEN-12.md`.
