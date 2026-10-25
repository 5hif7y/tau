# RESUMEN-15 - M4: `--print` sobre el agent loop

Fecha: 2026-10-25
Estado: M4 en progreso. Continúa `RESUMEN-14.md` (selección de tools).

## Implementado

- `--print`/`-p` ya no llama directamente al proveedor: usa el mismo agent loop
  que `--mode json`.
- Esto habilita en modo texto:
  - Las siete tools y el filtrado `--tools`/`--exclude-tools`/`--no-tools`.
  - `--session`, `--session-dir`, `-c`, `--session-id`, `--fork` y
    `--no-session`.
  - El historial de la rama activa y la persistencia de mensajes.
  - Hooks, reintentos y el resto del comportamiento del agente.
- El callback de texto imprime solo los deltas de texto del assistant, agrega
  un newline final si falta y guarda cada `message_end` en la sesión.
- `--mode json` mantiene el header de sesión y la secuencia de eventos JSON.
- La ayuda ya no marca las flags de sesión ni las de tools como exclusivas de
  JSON.

## Tests

- `test/cli_session.sh` ahora crea una sesión con `--print`, verifica el texto,
  el archivo y sus mensajes, y la continúa con `--print -c`.
- `test_session` sigue en 379 checks; `test_coding_tools` en 248.
- Matriz: 46/46 CTest en Debug GCC, Release GCC, Debug Clang, Clang
  ASan/UBSan+LSan y GCC ASan/UBSan+LSan.

## Pendiente

- Compactación y settings/`AGENTS.md`.
