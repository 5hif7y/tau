# RESUMEN-12 - M4: migración de sesiones v1/v2 a v3

Fecha: 2026-10-25
Estado: M4 en progreso. Continúa `RESUMEN-11.md` (flags de sesión).

## Implementado

### Migración automática al abrir

- `tau_session_open` ejecuta `migrate_session_file` antes de cargar el JSONL.
- Si el header no tiene `version`, se asume v1.
- v1 -> v2:
  - Asigna IDs cortos de 8 caracteres hexadecimales, únicos dentro de la
    sesión.
  - Construye la cadena `parentId` en el orden de las entradas.
  - Convierte `firstKeptEntryIndex` de compactación a `firstKeptEntryId`.
  - Actualiza el header a `version: 3`.
- v2 -> v3:
  - Cambia `message.role: "hookMessage"` por `"custom"`.
  - Actualiza el header a `version: 3`.
- El archivo se reescribe una sola vez, después de interpretar correctamente
  todas las líneas. Los archivos malformados se dejan al loader normal; las
  versiones
  mayores que 3 siguen devolviendo `TAU_ERR_UNSUPPORTED`.
- Los mensajes `custom` se conservan en el JSON, pero el modelo normalizado de
  `tau` los carga como `user`, porque todavía no existe un rol `custom`
  propio. Es una divergencia documentada para sesiones con extensiones.

## Tests

- `test_session`: 316 checks.
  - v1 sintético con dos mensajes, compactación y `hookMessage`.
  - Verifica IDs de 8 caracteres, cadena de parents, `firstKeptEntryId`,
    reescritura a v3, `custom` y migración idempotente al reabrir.
  - v2 sintético con IDs existentes y `hookMessage`.
  - v4 sigue rechazado como no soportado.
- Matriz: 45/45 CTest en Debug GCC, Release GCC, Debug Clang, Clang
  ASan/UBSan+LSan y GCC ASan/UBSan+LSan.

## Pendiente

- Compactación, settings/`AGENTS.md` y flags de sesión en `--print`. La
  extracción de ramas quedó en `RESUMEN-13.md`.
