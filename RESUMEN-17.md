# RESUMEN-17 - M4: compactación automática de contexto

Fecha: 2026-10-25
Estado: M4 en progreso. Continúa `RESUMEN-16.md` (settings, contexto y system
prompt).

## Implementado

- `src/coding/session.[ch]`:
  - Las entradas `compaction` guardan `summary`, `firstKeptEntryId` y
    `tokensBefore`, y se copian/liberan con el resto de entradas.
  - `tau_session_append_compaction` escribe la entrada con `usage` opcional y
    la convierte en la nueva hoja.
  - `tau_session_branch_indices` expone la ruta raíz-hoja en orden
    cronológico.
  - `tau_session_active_messages` proyecta el historial activo: inserta un
    mensaje de usuario con el prefijo/sufijo de resumen de `pi`, conserva los
    mensajes desde `firstKeptEntryId` hasta la compactación y agrega los
    posteriores. Las ramas abandonadas y el historial ya resumido quedan
    fuera.
- `src/coding/compaction.[ch]`:
  - Estimación de tokens por caracteres/4, incluyendo texto, thinking, tool
    calls, imágenes y tool results.
  - `tau_compaction_should_compact` evita underflow con
    `context_tokens >= window || reserve > window - tokens`.
  - `tau_compaction_plan_session` encuentra la última compactación, arrastra
    el resumen anterior y elige el punto de corte en el mensaje de usuario más
    cercano hacia atrás que deje aproximadamente `keepRecentTokens`.
  - `tau_compaction_summarize` hace una llamada one-shot al proveedor, sin
    tools, con el prompt estructurado de `pi` (goal, constraints, progress,
    decisions, next steps, critical context) y el prompt de actualización
    cuando hay resumen previo.
  - `tau_compaction_apply` agrega la entrada `compaction` a la sesión.
- `src/cli/main.c`:
  - Antes de crear el agente, si la compactación está habilitada y el contexto
    proyectado supera la ventana menos `reserveTokens`, resume y agrega la
    entrada; luego el agente carga el historial ya compactado.
  - La ventana del modelo sale del catálogo; para modelos desconocidos o
    `faux` se usa 128000.
  - En modo `faux`, el resumen usa una instancia separada con el texto
    `Compaction summary.` para no reutilizar la respuesta ni el tool call del
    agente principal.

## Tests

- `test_session`: 432 checks. Nuevo caso de append de compactación,
  proyección activa, persistencia/reload y continuación después de la
  compactación. La migración v1 ahora espera el resumen al inicio del
  historial activo.
- `test_compaction`: 61 checks. Estimación de tokens, umbral, plan de corte,
  resumen con `faux`, aplicación, resumen previo y presupuesto sin corte.
- `test/cli_compaction.sh`: tres turnos con `faux` y umbral forzado generan
  una entrada `compaction`; con `enabled:false` no se genera.
- Matriz: 51/51 CTest en Debug GCC, Release GCC, Debug Clang, Clang
  ASan/UBSan+LSan y GCC ASan/UBSan+LSan.

## Divergencias

- El corte se hace en límites de mensaje de usuario; no se parte un turno
  (la versión de `pi` soporta resúmenes de prefijo de turno).
- La compactación es automática antes del prompt. No hay `/compact` manual en
  el modo non-interactive ni un evento JSON específico de compactación.
- Para modelos desconocidos o `faux` se asume una ventana de 128000 tokens.

## Pendiente

- Compactación manual, usage/costos agregados, cache stats, skills, prompt
  templates y project trust.
- RPC y API C estable (M5).
