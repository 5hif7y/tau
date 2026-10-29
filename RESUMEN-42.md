# RESUMEN-42 - Normalización de imágenes y API C de imágenes

Fecha: 2026-10-28
Estado: implementado y verificado en las cinco matrices locales (67/67 en esa
rebanada).

Nota posterior: `RESUMEN-43.md` agrega adjuntos `@file`, detección de MIME por
bytes, providers personalizados en la API C y el cliente TypeScript de pi. La
suite actual tiene 74 tests y `test_embedded` 185 checks.

## Objetivo

Cerrar el follow-up de imágenes de `RESUMEN-41.md`:

- normalizar y redimensionar imágenes RPC según los límites del modelo;
- aceptar imágenes en la API C embebida;
- exponer imágenes top-level y de tool results en la vista de mensajes;
- mantener el comportamiento conservador de `pi` para imágenes inline.

## Comportamiento

Límites por defecto, iguales al perfil conservador de `pi`:

- 2000x2000 píxeles;
- 4.5 MiB (4.718.592 bytes) de payload base64;
- calidad JPEG 80.

Flujo:

1. Normalizar el MIME (minúsculas, quitar parámetros, `image/jpg` ->
   `image/jpeg`).
2. Aceptar PNG, JPEG, GIF, WebP y BMP.
3. PNG/JPEG/GIF/WebP que ya caben pasan byte a byte, sin re-codificar.
4. BMP siempre se decodifica y se convierte a PNG.
5. Las imágenes raster que exceden dimensiones o tamaño se redimensionan y
   re-codifican: primero PNG, luego JPEG con la calidad configurada y
   fallbacks 85/70/55/40; si hace falta, se reducen las dimensiones.
6. WebP sobredimensionado se omite con `TAU_ERR_UNSUPPORTED` porque stb no
   puede redimensionarlo.
7. Se añaden hints al texto de usuario:
   - `[Image converted from image/bmp to image/png.]` para conversiones;
   - `[Image: original WxH, displayed at WxH. Multiply coordinates by N.NN ...]`
     cuando cambian las dimensiones.
8. Una imagen inválida o no soportada se omite con `[Image omitted: ...]`; no
   falla el prompt completo. Base64 inválido, `type` incorrecto o `mimeType`
   ausente siguen siendo errores del comando.

## Cambios

### Terceros

- Vendorizados `stb_image` v2.30, `stb_image_resize2` v2.18 y
  `stb_image_write` v1.16, fijados en el commit
  `003501f6d7a8668ce8b6d875e34dd97ad0d5d5b5`.
- `third_party/stb/` contiene los headers, `LICENSE` y tres TUs de
  implementación propias de tau.
- `CMakeLists.txt` agrega el target `tau_stb`, lo enlaza a `tau_core`, lo
  incluye en instalación/export y enlaza `m` en Linux.
- Bajo `TAU_SANITIZE`, ASan sigue activo para `tau_stb`; UBSan se desactiva
  sólo para ese target porque el writer JPEG upstream usa shifts con signo
  intencionales.

### Módulo de imágenes

`src/coding/image.[ch]`:

- `tau_image_resize_options` y `tau_image_result` con ownership explícito;
- normalización de MIME y parseo de dimensiones WebP;
- decode/resize/encode con stb;
- límites de seguridad: 16384 por dimensión (stb) y 25.000.000 píxeles;
- helpers para hints y liberación.

### Modelo

`tau_ai_model` ahora incluye:

- `image_max_width`;
- `image_max_height`;
- `image_max_bytes`;
- `image_jpeg_quality`.

Las cuatro entradas del catálogo usan 2000/2000/4718592/80. Los modelos faux o
desconocidos usan los defaults del módulo.

### RPC

`src/cli/rpc.c` procesa las imágenes antes de encolarlas o enviarlas:

- `make_queued_message` recibe el modelo actual;
- `parse_rpc_images` decodifica base64, normaliza con el modelo y agrega
  imágenes + hints al mensaje;
- las colas idle y vivas conservan el mensaje completo;
- `prompt`, `steer` y `follow_up` comparten el mismo camino.

### API C

`include/tau/client.h` agrega:

- `tau_client_image` como entrada;
- `tau_client_image_view` como vista prestada;
- `tau_client_prompt_images`;
- `tau_client_steer_images`;
- `tau_client_follow_up_images`;
- `tau_client_message_image_at`;
- `image_count` en `tau_client_message`.

`src/api/client.c`:

- construye mensajes con texto e imágenes;
- normaliza con los límites del modelo y agrega hints;
- permite texto `NULL` cuando hay al menos una imagen;
- expone imágenes top-level y dentro de `tool_result` parts;
- mantiene `tau_client_prompt`, `tau_client_steer` y `tau_client_follow_up`
  como wrappers sin imágenes.

## Pruebas

- `test/test_image.c` (67 checks): defaults, pass-through PNG/WebP,
  normalización de MIME, resize de `wide.png` 2001x1 a 2000x1, conversión BMP,
  rechazo de WebP sobredimensionado, límites y errores.
- `test/test_embedded.c` (151 checks): prompt con imagen, prompt sólo imagen,
  resize con hint, omisión de WebP sobredimensionado con hint,
  `steer_images`, `follow_up_images`, vista de imágenes y errores de
  índices/entradas.
- `test/cli_rpc.sh`: fixtures reales de PNG/JPEG, persistencia de imágenes,
  prompt con `wide.png` que verifica el hint de 2001x1 -> 2000x1 y prompt con
  `wide.webp` que verifica la omisión con hint.
- `test/rpc_concurrency.py`: JPEG/GIF válidos en steer/follow-up durante un
  prompt con SSE pausado.
- Fixtures: `1x1.png`, `1x1.jpg`, `1x1.gif`, `1x1.webp`, `wide.png` (2001x1),
  `wide.webp` (2001x1) y `2x2.bmp`.

Resultado local:

- Debug GCC: 67/67.
- Release GCC: 67/67.
- Debug Clang: 67/67.
- GCC ASan/UBSan+LSan: 67/67.
- Clang ASan/UBSan+LSan: 67/67.

macOS clang queda a cargo del CI; el código nuevo usa sólo C99/POSIX y stb,
sin APIs específicas de Linux.

## Límites

- WebP sobredimensionado se omite en vez de convertirse; stb no soporta resize
  WebP.
- La API C no expone streaming incremental de tokens a nivel de provider. Desde
  `RESUMEN-43.md` acepta providers personalizados con respuesta completa.
- `--print`/CLI no aceptaba imágenes en esa rebanada; desde `RESUMEN-43.md`
  acepta adjuntos `@file` de texto e imágenes.
- La TUI (M6) sigue diferida.

## Siguiente

1. Retomar M6 (TUI) después de validar la paridad non-interactive.
