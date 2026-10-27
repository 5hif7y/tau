# Resumen 38 - Consistencia de `get_state.messageCount`

Fecha: 2026-10-27

## Objetivo

Alinear `get_state.messageCount` con `get_messages` y con la semántica de `pi`.
Antes, `messageCount` usaba `tau_session_active_messages()`, que proyecta el
contexto del modelo: excluye `bashExecution` excluidos y convierte los incluidos
a texto de usuario. Eso hacía que `messageCount` no coincidiera con el array
crudo de `get_messages` ni con `session.messages.length` de `pi`.

## Cambios

- `src/coding/session.[ch]`: nuevo
  `tau_session_active_message_count()`. Cuenta la misma proyección que
  `tau_session_active_messages_json()`: el mensaje de resumen de compactación
  más las entradas `type:"message"` desde `firstKeptEntryId` hasta la hoja,
  incluidas las `bashExecution`.
- `src/cli/rpc.c`: `get_state` usa el nuevo contador. `get_messages` y
  `messageCount` comparten ahora la misma definición.
- `test/rpc_bash_context.py`: tras ejecutar dos comandos `bash`, uno incluido y
  otro excluido del contexto, verifica que `get_state.messageCount` sea igual a
  la longitud de `get_messages`. También mantiene las comprobaciones de
  proyección y de `excludeFromContext`.

## Semántica

- `messageCount` incluye mensajes custom como `bashExecution`, aunque estén
  excluidos del contexto del modelo, igual que `session.messages.length` de
  `pi`.
- Tras una compactación, el resumen cuenta como un mensaje y sólo se cuentan
  las entradas desde `firstKeptEntryId`.
- `tau_session_active_messages()` sigue siendo la proyección para el modelo y no
  cambia.

## Verificación

- `rpc_bash_context.py` pasa con la nueva aserción.
- `test_export_html` mantiene 116 checks; `test_session` 526 y `test_bash_exec`
  53.
- Cinco matrices locales en 66/66: Debug GCC, Release GCC, Debug Clang,
  GCC ASan/UBSan+LSan y Clang ASan/UBSan+LSan.
- CI Linux y macOS se valida con el commit de este resumen.

## Límites

- La proyección de `tau` todavía no incluye `branch_summary` ni
  `custom_message` como mensajes de contexto. Por eso `messageCount` coincide
  con `get_messages` para las entradas soportadas, pero no cubre aún esos tipos
  de `pi`.
- No cambia el contrato de `get_messages` ni la proyección usada para el modelo.

## Próximos pasos

1. Ampliar la API C con steering/follow-up y acceso tipado a mensajes.
2. Añadir `branch_summary`/`custom_message` a la proyección de contexto.
3. Retomar M6 (TUI) después de validar los follow-ups opcionales.
