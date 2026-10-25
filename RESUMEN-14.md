# RESUMEN-14 - M4: selección de tools en la CLI

Fecha: 2026-10-25
Estado: M4 en progreso. Continúa `RESUMEN-13.md` (extracción de ramas).

## Implementado

- `tau_coding_tools_select` filtra un array de tools en sitio.
- `--tools`/`-t` acepta una allowlist separada por comas con nombres exactos,
  `*` o prefijos con `*` (`read`, `re*`, `*`).
- También acepta solo modificadores `+name`/`-name`, aplicados en orden sobre
  las siete tools por defecto. Mezclar nombres planos con modificadores es un
  error.
- `--exclude-tools`/`-xt` aplica una denylist con la misma sintaxis de nombres
  y patrones.
- `--no-tools`/`-nt` desactiva todas las tools.
- Los nombres desconocidos se ignoran, igual que en `pi`; el resultado puede
  quedar vacío.
- La CLI aplica el filtro antes de construir `tau_agent`, por lo que el modelo
  solo recibe las declaraciones seleccionadas.

## Tests

- `test_coding_tools`: 248 checks.
  - Allowlist, `*`, prefijo `re*`, denylist, modificadores, `--no-tools`,
    mezcla inválida y lista vacía.
- Nuevo `cli_json_tools` con `--tools read,write --exclude-tools write`.
- Matriz: 46/46 CTest en Debug GCC, Release GCC, Debug Clang, Clang
  ASan/UBSan+LSan y GCC ASan/UBSan+LSan.

## Pendiente

- Compactación y settings/`AGENTS.md`. Las flags de sesión en `--print`
  quedaron en `RESUMEN-15.md`.
