# Resumen 20 - Totales de usage/costos y estadísticas de sesión

Fecha: 2026-10-24

## Objetivo

Agregar los totales de tokens y costos de una sesión, incluyendo la historia
que fue compactada, y exponer contadores de mensajes, tool calls y tool results.
El cálculo sigue a `getSessionStats` de `pi` y queda disponible para la API C,
RPC y una futura TUI.

## Implementación

- `src/coding/usage.[ch]`:
  - `tau_usage_totals` agrupa input, output, cache read, cache write, total de
    tokens y los cinco costos (input, output, cache read, cache write, total).
  - `tau_usage_totals_add` suma un `tau_ai_usage` y recalcula `total_tokens`.
    Los contadores de tokens saturan en `UINT64_MAX` en vez de desbordar.
  - `tau_session_stats_get` recorre **todas** las entradas de la sesión, no
    sólo la rama activa, y devuelve:
    - `user_messages`, `assistant_messages`, `tool_calls`, `tool_results` y
      `total_messages`;
    - los totales de usage/costos.
- `tau_session_entry_view` expone `usage`:
  - mensajes: apunta al usage del mensaje (assistant y tool result);
  - entradas `usage`, `compaction` y `branch_summary`: apunta al usage
    almacenado cuando existe;
  - otras entradas: `NULL`.
- `session_entry` conserva el usage de entradas `usage`, `compaction` y
  `branch_summary`, y `entry_copy` lo preserva en fork/branch.
- `tau_session_append_usage` y `tau_session_append_compaction` copian el usage
  a la entrada en memoria, además de serializarlo.
- Los mensajes `toolResult` serializan su usage cuando no es cero y lo
  restauran al abrir una sesión. Esto mantiene los totales tras un round-trip
  JSONL.
- `CMakeLists.txt` incluye `src/coding/usage.c`.

## Semántica

- Se cuentan assistant messages y tool results, igual que `pi`.
- `total_tokens` es input + output + cache read + cache write.
- Los costos se suman por componente y en total.
- Las entradas compactadas siguen contando para tokens y costos, porque
  reflejan consumo ya facturado.
- La saturación de tokens es una divergencia deliberada del port en C: `pi`
  usa números JS y pierde precisión antes de desbordar.

## Tests

- `test/test_usage.c` (154 checks):
  - inicialización y suma de totales;
  - saturación de tokens;
  - conteo de mensajes, tool calls y tool results;
  - agregación de assistant, tool result, `usage`, `compaction` y
    `branch_summary`;
  - punteros de usage en `tau_session_entry_view`;
  - round-trip guardar/abrir con usage de tool result y compactación;
  - estadísticas sobre todas las entradas después de un branch.
- Suite completa: 56 tests CTest (38 unitarios + 18 CLI), verdes en Debug GCC,
  Release GCC, Debug Clang, GCC ASan/UBSan+LSan y Clang ASan/UBSan+LSan.

## Archivos

- `src/coding/usage.c`, `src/coding/usage.h`
- `src/coding/session.c`, `src/coding/session.h`
- `test/test_usage.c`
- `CMakeLists.txt`
- `README.md`, `PLAN-1.md`, `docs/PORT-PLAN.md`

## Siguiente

Project trust (`--approve`/`--no-approve`, trust store) y compactación manual.
