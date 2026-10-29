# RESUMEN-41 - Imágenes base64 en RPC

Fecha: 2026-10-28
Estado: implementado y verificado en las cinco matrices locales y en CI
(Linux GCC/Clang y macOS clang).

## Objetivo

Cerrar el rechazo explícito de `images` en RPC. `pi` acepta un array opcional
de `ImageContent` en `prompt`, `steer` y `follow_up`; ahora `tau` hace lo mismo
y conserva las imágenes en las colas, la sesión, `get_messages` y los eventos.

Forma aceptada:

```json
{"type":"image","data":"<base64>","mimeType":"image/png"}
```

El texto puede ser vacío si hay al menos una imagen. Si no hay texto ni
imágenes, se mantiene el error `Message cannot be empty`.

## Cambios

### Parseo y validación

`src/cli/rpc.c` añade:

- lectura directa del array `images` del comando JSON;
- decodificación base64 con `tau_base64_decode`;
- validación de que cada elemento sea un objeto con `type:"image"`, `data`
  string y `mimeType` no vacío;
- creación de contenido `TAU_AI_CONTENT_IMAGE` mediante
  `tau_ai_content_set_image`.

`images:null` se trata como ausente. Un array mal formado, un tipo distinto de
`image`, base64 inválido o `mimeType` ausente devuelven una respuesta
`success:false` y no encolan nada.

### Colas con mensajes completos

Antes, `state->steering` y `state->follow_up` guardaban sólo `tau_str`. Ahora
guardan `tau_ai_message` completos:

- `rpc_queue_push` mueve el mensaje a la cola;
- `rpc_queue_clear`, `rpc_queue_remove_last` y `rpc_queue_remove_text` liberan
  el mensaje y su contenido;
- `queue_to_array` sigue emitiendo sólo el texto para `queue_update` y
  `clear_queue`, igual que `pi`;
- `enqueue_pending_messages` reinyecta el mensaje completo en el agente, así
  que las imágenes de una cola idle o viva no se pierden.

`rpc_prompt` construye un mensaje de usuario con texto e imágenes y llama a
`tau_agent_prompt_message` en lugar de `tau_agent_prompt`. La validación de
imágenes ocurre antes de la compactación automática para no compactar si el
comando es inválido.

## Pruebas

`test/cli_rpc.sh` cubre:

- `prompt` con imagen;
- `steer` idle con imagen y entrega en el siguiente prompt;
- `follow_up` idle con imagen;
- persistencia en una sesión JSONL y lectura de la imagen desde un proceso
  nuevo con `get_messages`;
- base64 inválido, `type` distinto de `image` y `mimeType` ausente;
- `queue_update`/`clear_queue` siguen mostrando sólo texto.

`test/rpc_concurrency.py` añade imágenes a un `steer` y un `follow_up`
enviados durante un prompt con SSE pausado, y verifica que `get_messages`
devuelve los datos y MIME originales.

Las cinco matrices locales pasan 66/66: Debug GCC, Release GCC, Debug Clang,
GCC ASan/UBSan+LSan y Clang ASan/UBSan+LSan. CI run `40792926124` pasó los seis
jobs, incluido macOS clang.

## Límites

- No se normalizan ni redimensionan imágenes según los límites del modelo.
  `pi` aplica `inputLimits.images.resize`; eso queda como follow-up.
- `queue_update` y `clear_queue` sólo devuelven texto, no las imágenes
  adjuntas, igual que la superficie de `pi`.
- La API C embebida sigue aceptando sólo texto en `tau_client_prompt`,
  `tau_client_steer` y `tau_client_follow_up`.
- La vista tipada de mensajes de la API C no expone imágenes; el JSON de
  eventos y la sesión sí.
- No hay entrada de imágenes desde `--print`/CLI en esta rebanada.

## Siguiente

1. Considerar normalización/redimensionado de imágenes y su exposición en la
   API C.
2. Retomar M6 (TUI) después de validar los follow-ups opcionales.
