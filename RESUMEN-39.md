# RESUMEN-39 - custom_message y branch_summary

Fecha: 2026-10-27
Estado: implementado y verificado en las cinco matrices locales y en CI
(Linux GCC/Clang y macOS clang).

## Objetivo

Cerrar la brecha de proyección de las entradas de sesión `custom_message` y
`branch_summary`, que `pi` convierte en mensajes de agente y que `tau` todavía
ignoraba en el contexto del modelo, en `get_messages`, en `messageCount` y en
el HTML exportado.

## Cambios

### Sesión

`src/coding/session.[ch]` ahora parsea y conserva:

- `custom_message`: `customType`, `content` (string o array de texto/imagen),
  `display` y `details`.
- `branch_summary`: `summary`, `fromId` y `details`.
- El `timestamp` ISO de cada entrada se convierte a milisegundos Unix con un
  parser propio (`days_from_civil`), sin depender de `timegm` ni de extensiones
  no POSIX.

La vista pública `tau_session_entry_view` expone los nuevos campos:
`timestamp_ms`, `branch_from_id`, `custom_type`, `custom_content_json`,
`custom_display` y `details_json`.

### Contexto del modelo

`tau_session_active_messages()` proyecta:

- `custom_message` como mensaje de usuario con su contenido.
- `branch_summary` con `summary` como mensaje de usuario envuelto en los
  marcadores de `pi`:

  ```text
  The following is a summary of a branch that this conversation came back from:

  <summary>
  ...
  </summary>
  ```

- Las entradas `branch_summary` sin `summary` se omiten, igual que
  `sessionEntryToContextMessages` en `pi`.
- La compactación sigue proyectándose a texto de usuario para el modelo.

### RPC

`tau_session_active_messages_json()` usa ahora las formas de agente de `pi`:

- `message`: mensaje crudo.
- `bashExecution`: mensaje crudo, incluido `excludeFromContext`.
- `custom`: `{role, customType, content, display, details?, timestamp}`.
- `branchSummary`: `{role, summary, fromId, timestamp}`.
- `compactionSummary`: `{role, summary, tokensBefore, timestamp}`.

Esto sustituye la proyección anterior que sintetizaba un mensaje `user` para la
compactación. `tau_session_active_message_count()` cuenta exactamente las mismas
entradas que el array JSON, por lo que `get_state.messageCount` sigue siendo
igual a `len(get_messages)`.

### HTML

`src/coding/export_html.c` renderiza `custom_message` como una tarjeta propia,
con badge de `customType`, marca `hidden` cuando `display` es falso, Markdown
para las partes de texto e imágenes inline para las partes de imagen. Los
metadatos de la barra lateral cuentan custom messages y branch summaries como
mensajes.

## Pruebas

- `test_session`: 581 checks. Nuevo caso con mensajes, `custom_message`,
  `branch_summary` válido, `branch_summary` sin summary y mensaje final;
  verifica vista, contexto, `get_messages`, `messageCount` y el nuevo
  `compactionSummary`.
- `test_export_html`: 132 checks. Nuevo caso con contenido custom de texto e
  imagen, `display:false`, branch summary y conteos de la barra lateral.
- `cli_rpc.sh`: nuevo caso que carga una sesión JSONL con `custom_message` y
  `branch_summary`, comprueba sus roles en `get_messages` y que
  `messageCount` sea 3.
- Las cinco matrices locales pasan 66/66: Debug GCC, Release GCC, Debug Clang,
  GCC ASan/UBSan+LSan y Clang ASan/UBSan+LSan. CI run `40535778526` pasó los
  seis jobs, incluido macOS clang.

## Divergencias y límites

- No se añadieron APIs de append para `custom_message` ni `branch_summary`;
  `tau` puede leerlos y proyectarlos desde sesiones existentes, pero todavía no
  los crea desde RPC o la API C. La creación de branch summaries por `fork`
  con resumen sigue fuera de alcance.
- Los `details` se conservan y se emiten en `get_messages`, pero el HTML no los
  renderiza como panel interactivo.
- La verificación macOS pasó en CI (run `40535778526`).

## Siguiente

1. Ampliar la API C con steering/follow-up y acceso tipado a mensajes.
2. Retomar M6 (TUI) después de validar los follow-ups opcionales.
