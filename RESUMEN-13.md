# RESUMEN-13 - M4: extracción de una rama a una sesión nueva

Fecha: 2026-10-25
Estado: M4 en progreso. Continúa `RESUMEN-12.md` (migración v1/v2).

## Implementado

### `tau_session_create_branched`

- `tau_session_create_branched(source, leaf_id, cwd, path, &out, err)` crea un
  archivo nuevo con solo el camino root-to-leaf de la sesión fuente.
- `leaf_id == NULL` usa el leaf actual de la fuente.
- El header nuevo tiene `id` y `timestamp` nuevos, el cwd indicado (o el de la
  fuente si `cwd` es NULL) y `parentSession` igual a la ruta de la fuente cuando
  ésta es persistente.
- Las entradas conservan sus IDs, timestamps y parents; como el camino incluye
  todos los ancestros, la cadena queda lineal y válida.
- El leaf de la sesión nueva es la entrada seleccionada.
- La escritura usa creación exclusiva: si el destino ya existe, devuelve
  `TAU_ERR_IO` y no reemplaza nada.
- Un leaf inexistente devuelve `TAU_ERR_INVALID`; una fuente sin leaf devuelve
  el mismo error.
- La fuente no se modifica.

### Refactor de la rama activa

- `collect_branch_indices` centraliza el recorrido leaf-to-root, la detección
  de parents rotos/ciclos y el orden cronológico.
- `tau_session_active_messages` usa el helper y mantiene el mismo contrato de
  copias profundas.

## Tests

- `test_session`: 379 checks.
  - Extracción de la rama activa con tres entradas y parents preservados.
  - Extracción de una rama abandonada con `leaf_id == NULL`.
  - `parentSession`, cwd, leaf, historial activo y fuente intacta.
  - Destino existente, leaf inexistente y reapertura del archivo extraído.
- Matriz: 45/45 CTest en Debug GCC, Release GCC, Debug Clang, Clang
  ASan/UBSan+LSan y GCC ASan/UBSan+LSan.

## Pendiente

- Compactación, settings/`AGENTS.md`, `--tools` (hecho en `RESUMEN-14.md`) y
  flags de sesión en `--print`.
