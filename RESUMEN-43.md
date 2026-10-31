# RESUMEN-43 - Adjuntos @file, MIME, providers personalizados e interop con pi

Fecha: 2026-10-28
Estado: implementado y verificado en las cinco matrices locales (74/74).

## Objetivo

Cerrar los huecos non-interactive que quedaban después de `RESUMEN-42.md`:

- aceptar adjuntos `@file` en `--print` y `--mode json`, con el mismo
  comportamiento que `pi`;
- detectar el MIME de imágenes por bytes en vez de depender de la extensión;
- permitir providers personalizados en la API C embebida;
- probar el `RpcClient` real de `pi` contra el binario `tau`.

## 1. Adjuntos `@file`

`src/coding/attachments.[ch]` construye el mensaje de usuario del primer prompt.
La CLI trata cualquier argumento posicional que empiece por `@` como un adjunto.

Comportamiento:

- Un archivo de texto se envuelve como
  `<file name="ruta-absoluta">\ncontenido\n</file>\n`; el contenido se
  sanitiza a UTF-8 válido y se elimina un BOM inicial.
- Una imagen se adjunta como contenido de imagen y se agrega un bloque
  `<file name="...">` al texto, con el hint de resize cuando corresponde.
- Los archivos vacíos se omiten.
- Un archivo inexistente o un directorio es fatal.
- Se permite un prompt sólo con imágenes (texto `NULL`).
- La normalización usa los límites del modelo de catálogo; si no hay modelo de
  catálogo se usan los defaults de `pi` (2000x2000, 4.718.592 bytes de base64,
  JPEG calidad 80).
- Si una imagen no se puede procesar, se omite con un hint en vez de fallar el
  prompt completo; `TAU_ERR_NOMEM` sigue siendo fatal.

La ayuda de la CLI documenta `@path` como adjunto del primer prompt.

## 2. Detección de MIME

`tau_image_detect_mime()` en `src/coding/image.c` inspecciona los bytes iniciales
y devuelve un string estático:

- PNG: firma completa, chunk `IHDR` válido y rechazo de APNG (`acTL` antes de
  `IDAT`);
- JPEG/JFIF: `ff d8 ff`, rechazando el marcador `ff f7`;
- GIF: `GIF87a`/`GIF89a`;
- WebP: `RIFF....WEBP`;
- BMP: cabecera `BM` con tamaños, offsets, planos y bits por píxel válidos.

La detección se usa en `@file` y en los tests; el flujo RPC/API C sigue
normalizando el MIME declarado por el cliente.

## 3. Providers personalizados en la API C

`include/tau/client.h` agrega:

- `tau_client_tool_call` (`id`, `name`, `arguments_json`);
- `tau_client_provider_response` (texto, tool calls, stop reason, error, usage y
  costo);
- `tau_client_provider_fn` y los campos `provider_fn`/`provider_ctx` de
  `tau_client_config`.

Cuando `provider_fn` no es `NULL`, el cliente no busca el provider en el
catálogo ni resuelve auth por API key: usa el callback. El modelo
`provider/id[:thinking]` sigue aportando los metadatos de sesión. El request que
recibe el callback es un JSON compacto con `provider`, `model`, `systemPrompt`,
`baseUrl`, `apiKey`, `maxTokens`, `temperature` opcional, `thinkingLevel`,
`messages` y `tools`.

La respuesta se adapta a un `tau_ai_message`:

- `text` se agrega como contenido de texto;
- `tool_calls` se agregan como tool calls y validan `id`/`name`;
- `stop_reason` acepta `stop`, `tool_use`/`tool_call`, `length` y `error`; si
  falta, se infiere `tool_use` cuando hay tool calls y `stop` en caso contrario;
- se copian los tokens de input/output/cache y `cost_total`;
- `error_message` marca el mensaje como error;
- un retorno distinto de cero del callback se traduce a `TAU_ERR_PROVIDER`.

El provider personalizado es síncrono y devuelve una respuesta completa. También
puede emitir deltas de texto con `emit_text`/`emit_ctx`, que llegan al callback
de eventos como `message_update`; no hay streaming de tool calls ni de thinking
y el provider emite un único `done`.

El cliente copia el nombre del provider en `client->provider_id` antes de
asignarlo a `custom_provider.api`. Esto evita un `stack-use-after-return`
detectado por ASan: `tau_ai_model_spec.provider` es un array en el stack de
`tau_client_new`.

## 4. Interop con el `RpcClient` de pi

`test/rpc_pi_client.mjs` importa el `rpc-client.ts` real de `pi` con
`--experimental-strip-types`. Como `RpcClient` hace
`spawn("node", [cliPath, "--mode", "rpc", ...])`, el test escribe un shim `.mjs`
temporal que reenvía argumentos y señales al binario nativo `tau` mediante
`TAU_BIN`.

El escenario cubre:

- `getState()` con el provider `faux`;
- `getAvailableModels()`;
- `promptAndWait()` y eventos `agent_start`/`agent_end`/`agent_settled`;
- `getLastAssistantText()`;
- un prompt con imagen PNG base64 y su persistencia en `getMessages()`;
- `getSessionStats()`;
- `bash()` con salida y exit code.

CMake registra `cli_rpc_pi_client` sólo si hay Node >=22 y encuentra
`rpc-client.ts`. La ruta se auto-detecta en un checkout hermano de `pi` o se
pasa con `-DTAU_PI_RPC_CLIENT=...`. El test no necesita `node_modules` ni
`dist` de `pi`.

## Archivos

- `src/coding/attachments.[ch]` y `test/test_attachments.c`.
- `src/cli/main.c`: parseo `@file`, construcción del mensaje, prompt sólo imagen
  y ayuda.
- `src/coding/image.[ch]` y `test/test_image.c`: sniffing de MIME.
- `include/tau/client.h`, `src/api/client.c` y `test/test_embedded.c`:
  providers personalizados.
- `test/rpc_pi_client.mjs` y `test/CMakeLists.txt`: interop opcional.
- `CMakeLists.txt`: compilación de `attachments.c`.

## Pruebas

- `test_attachments`: 26 checks (texto, sólo imagen, `/dev/null`, archivo
  inexistente y omisión de WebP sobredimensionado).
- `test_image`: 82 checks (incluye detección de MIME y APNG/JPEG rechazados).
- `test_embedded`: 188 checks (incluye provider personalizado con tool call
  `write`, archivo `custom.txt`, segundo turno, usage y error del provider).
- Tests CLI nuevos: `cli_print_image`, `cli_json_image_attachment`,
  `cli_json_text_attachment`, `cli_attachment_missing` y
  `cli_attachment_rpc` (rechazo de `@file` en RPC).
- `cli_rpc_pi_client`: usa Node v26.12.0 y el `RpcClient` real.

Resultado local:

- Debug GCC: 74/74.
- Release GCC: 74/74.
- Debug Clang: 74/74.
- GCC ASan/UBSan+LSan: 74/74.
- Clang ASan/UBSan+LSan: 74/74.

La suite base sin dependencias opcionales es 69 tests (45 unitarios + 24 CLI).
Con Python 3 son 73; con Node >=22 y la fuente de pi son 74.

macOS clang quedó verde en CI para `3a62d7a`, así que la paridad de plataforma
de esta rebanada está verificada.

## Límites y divergencias

- Un WebP sobredimensionado se omite con hint de forma definitiva; `stb` no
  decodifica WebP para redimensionarlo.
- El backpressure de stdout era bloqueante en esta rebanada; se resolvió
  después con el writer con cola de `RESUMEN-44.md`.
- Los callbacks C de tools siguen siendo síncronos y no se solapan.
- Los providers personalizados de la API C devuelven una respuesta completa y
  pueden emitir deltas de texto; no hay streaming de tool calls ni de thinking.
- `@file` aplica al primer prompt de `--print`/`--mode json`; RPC usa el array
  `images`.
- El test de interop es opcional: requiere Node >=22 y la fuente de `pi`.

## Siguiente

El trabajo quedó en el commit `3a62d7a`, con la suite Linux 74/74 verde en las
cinco configuraciones locales y CI verde en Linux y macOS. La rebanada posterior
del writer de stdout (`RESUMEN-44.md`) añade un test y deja la suite en 75/75.

1. Follow-ups opcionales: tools asíncronas para overlap real y
   `extension_ui_*`/extensiones TS si entran en alcance. El writer de stdout se
   completó en `RESUMEN-44.md`.
2. Retomar M6 (TUI) después de validar los follow-ups opcionales.

La lista transparente y actualizada vive en `TODO.md`.
