# RESUMEN-40 - API C: steering, follow-up y mensajes tipados

Fecha: 2026-10-27
Estado: implementado y verificado en las cinco matrices locales; falta la
confirmación de macOS en CI.

## Objetivo

Ampliar la API C embebida para que un consumidor pueda:

- encolar `steer` y `follow_up` desde el callback de eventos de un prompt
  síncrono;
- descartar las colas pendientes;
- leer el transcript del agente con una vista tipada de rol, timestamp,
  número de bloques y texto.

La API sigue siendo síncrona: hay un solo prompt a la vez y el agente no tiene
mutex. Por eso steering/follow-up están pensados para llamarse desde el callback
de eventos, en el mismo hilo que ejecuta el agente.

## Cambios

### Header público

`include/tau/client.h` añade:

- `tau_client_role`: `SYSTEM`, `USER`, `ASSISTANT`, `TOOL_RESULT`, `UNKNOWN`.
- `tau_client_message`: `role`, `timestamp_ms`, `content_count`, `text`,
  `text_len`.
- `tau_client_steer(client, text, error)`.
- `tau_client_follow_up(client, text, error)`.
- `tau_client_clear_queues(client)`.
- `tau_client_message_at(client, index, out, error)`.

`tau_client_message_at` devuelve una vista prestada. `text` concatena los
bloques de texto y el texto de tool results; no incluye argumentos de tool calls
ni imágenes. El puntero es válido hasta la siguiente llamada a
`tau_client_message_at`, una operación de prompt/cola o `tau_client_free`.

### Implementación

`src/api/client.c` añade:

- un `tau_str message_text` reutilizable para construir el texto prestado;
- un helper que crea un mensaje de usuario y lo encola como steering o
  follow-up, copiando el texto y liberando el mensaje temporal;
- mapeo de roles internos a `tau_client_role`;
- validación de índice y de argumentos nulos con `TAU_STATUS_INVALID`.

Los errores internos se convierten al `tau_status` público mediante el mismo
mapeo que usa el resto de la API. Un fallo de memoria al crear el mensaje de
cola también se normaliza a `TAU_STATUS_NOMEM`.

## Pruebas

`test/test_embedded.c` pasa de 32 a 99 checks. El callback de eventos ahora
puede encolar un mensaje cuando ve el `message_end` de un assistant. Se cubre:

- steering durante el prompt: el transcript queda como usuario, assistant,
  usuario steer, assistant;
- follow-up durante el prompt: misma forma, con el texto de follow-up;
- `tau_client_clear_queues` descarta un follow-up idle antes del siguiente
  prompt;
- `tau_client_message_at` verifica rol, texto, longitud, `content_count` y
  timestamp de cada mensaje;
- índices fuera de rango, cliente nulo, `out` nulo y textos nulos devuelven
  `TAU_STATUS_INVALID`;
- las pruebas siguen usando solo headers públicos.

Las cinco matrices locales pasan 66/66: Debug GCC, Release GCC, Debug Clang,
GCC ASan/UBSan+LSan y Clang ASan/UBSan+LSan. La verificación macOS queda
pendiente de CI.

## Divergencias y límites

- La API C no es thread-safe. Steering/follow-up deben llamarse desde el
  callback de eventos o desde el mismo hilo que ejecuta el prompt.
- `tau_client_message_at` no expone los argumentos de tool calls, las imágenes
  ni los detalles de tool results; para eso sigue estando el JSON de eventos o
  el archivo de sesión.
- No hay streaming incremental propio ni providers personalizados en esta
  rebanada.
- La API sigue ejecutando un prompt a la vez.

## Siguiente

1. Verificar macOS en CI.
2. Retomar M6 (TUI) después de validar los follow-ups opcionales.
