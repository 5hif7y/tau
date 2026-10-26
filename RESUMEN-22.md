# Resumen 22 - Compactación manual y eventos JSON

Fecha: 2026-10-25

## Objetivo

Agregar compactación manual al modo non-interactive de `tau`, reutilizando el
planificador y el resumen de la compactación automática. La entrada es
`--compact [instructions]`: compacta la sesión seleccionada, no envía un
prompt al agente y termina. El texto posicional opcional se usa como
instrucciones adicionales para el resumen.

## Implementación

- `src/coding/compaction.[ch]`:
  - `tau_compaction_result` guarda `applied`, `summary`,
    `first_kept_entry_id`, `entry_id`, `tokens_before`,
    `estimated_tokens_after` y `usage`.
  - `tau_compaction_options` agrupa proveedor, credenciales, modelo,
    thinking, instrucciones, `keep_recent_tokens` y `require_plan`.
  - `tau_compaction_run` planifica, resume con una llamada one-shot, agrega la
    entrada `compaction` y completa el resultado. Con `require_plan` en
    `false` un plan inválido es un no-op; con `true` devuelve
    `TAU_ERR_STATE` y el mensaje
    `Nothing to compact (session too small or already compacted)`.
  - `tau_compaction_result_to_json` serializa el resultado con los nombres de
    `pi`: `summary`, `firstKeptEntryId`, `tokensBefore`,
    `estimatedTokensAfter` y `usage`.
- `src/cli/main.c`:
  - La compactación automática ahora usa `tau_compaction_run` en vez de
    duplicar el resumen y el append.
  - `--compact` se enruta a `cmd_agent` sin exigir `--print` ni `--mode json`.
  - En modo texto imprime el resumen. En `--mode json` emite
    `{"type":"compaction_start","reason":"manual"}` y
    `{"type":"compaction_end","reason":"manual","result":...}` después del
    header de sesión.
  - El `keepRecentTokens` usado es el de settings; `compaction.enabled` sólo
    controla la compactación automática, igual que `pi`.
- La compactación manual respeta la sesión activa (`--session`, `-c`,
  `--session-id`, `--fork`) y las reglas de project trust ya existentes.

## Pruebas

- `test_compaction`: 95 checks. Nuevo caso para `tau_compaction_run` con
  instrucciones personalizadas, resultado completo, JSON, no-op permitido y
  error de segunda compactación manual. El proveedor de prueba envuelve a
  `faux` y verifica que las instrucciones llegan al prompt de resumen.
- `test/cli_compaction.sh`: además de la compactación automática y el caso
  `enabled:false`, cubre `--compact` en texto, instrucciones posicionales,
  eventos JSON, segunda compactación fallida y sesión demasiado pequeña.
- `58` tests CTest (39 unitarios + 19 CLI), verdes en Debug GCC, Release GCC,
  Debug Clang, GCC ASan/UBSan+LSan y Clang ASan/UBSan+LSan.

## Divergencias

- `--compact` es una extensión de la CLI de `tau`; `pi` sólo expone la
  compactación manual desde el modo interactivo y RPC. El comando interactivo
  `/compact` y el comando RPC `compact` quedan para M5.
- La compactación automática no emite eventos JSON propios; la manual sí emite
  `compaction_start`/`compaction_end` con `reason:"manual"`.
- El corte sigue sin partir turnos: usa el mensaje de usuario más cercano
  hacia atrás como `firstKeptEntryId`.

## Siguiente

Implementar RPC y la API C estable (M5), reutilizando `tau_compaction_run` para
el comando `compact` y manteniendo el mismo resultado JSON.
