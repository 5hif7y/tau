# RESUMEN-9 - M4: branching y fork de sesiones

Fecha: 2026-10-25
Estado: M4 en progreso. Continúa `RESUMEN-8.md` (sesiones JSONL v3 y
`--mode json`).

## Implementado

### Branching en memoria (`tau_session_branch`)

- Mueve el leaf a cualquier entrada existente sin modificar ni borrar el resto
  del árbol.
- El siguiente append crea un hijo de esa entrada, generando una rama nueva.
- `tau_session_reset_leaf` vuelve a leaf `NULL` para empezar una raíz nueva.
- La operación no escribe el archivo: el árbol JSONL ya contiene todas las
  entradas y el leaf es estado de la sesión abierta, igual que en `pi`.

### Fork (`tau_session_fork`)

- Crea una sesión nueva con header propio: nuevo `id`, `timestamp`, `cwd` y
  `parentSession` apuntando al archivo de origen.
- Copia todas las entradas del origen preservando `id`, `parentId`, timestamps,
  JSON crudo y mensajes tipados.
- Conserva el leaf del origen, incluso si apunta a una rama anterior.
- Escribe el archivo nuevo de forma exclusiva (`O_EXCL`), con modo `0600`.
- Si el destino ya existe, devuelve error y no deja una sesión parcial en
  memoria.

## Tests

- `test_session`: 216 checks.
  - Branching: parent links, leaf, round-trip a disco y entrada inexistente.
  - Fork: header nuevo, `parentSession`, copia de entradas, leaf preservado,
    append posterior y rechazo de destino existente.
- Matriz: Debug GCC, Release GCC, Debug Clang, Clang ASan/UBSan+LSan y GCC
  ASan/UBSan+LSan.

## Pendiente

- Fork desde CLI (`--fork <path|id>`).
- `createBranchedSession` (extraer solo el camino activo a un archivo nuevo).
- Migración v1/v2, compactación, `-c`/`--session-id`/`--tools` y
  settings/`AGENTS.md`. El descubrimiento de directorio quedó en
  `RESUMEN-10.md`.
