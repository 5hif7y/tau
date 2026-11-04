# RESUMEN-52 - Replay de razonamiento y búsqueda de modelos

Fecha: 2026-11-04
Estado: implementado, verificado en local (Debug, Release, ASan/UBSan+LSan y
`TAU_WITH_LUA=OFF`) y publicado en `bdda536`. CI pendiente de confirmar.

## Objetivo

Cerrar los puntos 3 y 4 de `TODO.md` dentro del alcance confirmado
(OpenAI/Anthropic-compatible):

3. Replay de razonamiento en `openai-responses`.
4. Catálogo y listado de modelos con búsqueda difusa.

## 3. Replay de razonamiento (`openai-responses`)

### Problema

El API Responses sin `store` exige reenviar los items de razonamiento con su
`id` (`rs_*`) y `encrypted_content`, junto con las `function_call` pareadas
(`fc_*`). tau solo guardaba el `call_id`, así que cada turno perdía el
razonamiento previo y el modelo no podía continuar el hilo.

### Implementación

- **Ids compuestos**: la tool call guarda `call_id|fc_id` (el mismo encoding
  que usa pi). Los resultados de tool y la sesión conservan el id compuesto; al
  construir el request se separa en `call_id` y `id`.
- **Firma del thinking**: al recibir `response.output_item.done` de tipo
  `reasoning` se serializa el item completo (id, summary/content y
  `encrypted_content`) en `thinkingSignature`. El campo ya se persistía en las
  sesiones y se copiaba con `tau_ai_message_copy`, así que no hay cambios de
  formato.
- **`include`**: con un `thinking_level` distinto de `off` el request agrega
  `"include":["reasoning.encrypted_content"]`.
- **Replay pareado**: se reenvían los items de razonamiento en orden, seguidos
  de `message`/`function_call`, incluyendo el `id` de la tool call. La regla de
  seguridad es la de pi: si algún tool call del turno no tiene la mitad `fc_*`,
  se omiten los items de razonamiento y los ids (historiales extranjeros o
  mezclados siguen funcionando).
- **Backfill**: si `output_item.done` no trae `encrypted_content` pero
  `response.completed.response.output` sí (caso Azure), se actualiza la firma
  con el item del evento terminal.

### Límite aceptado

El replay requiere que el item tenga `id` y `encrypted_content` no vacío. Si
el proveedor compatible no los entrega, se degrada al comportamiento anterior
(sin razonamiento reenviado), sin fallar el turno.

## 4. Catálogo y búsqueda difusa

### Núcleo

`src/ai/model.c` agrega:

- `tau_ai_model_match_text(query, text)`: match exacto, prefijo, substring y
  subsecuencia difusa (case-insensitive, premia rachas y límites de palabra).
- `tau_ai_model_match_score(query, model)`: puntúa id, nombre, proveedor y la
  cadena combinada; un match de id gana al de nombre/proveedor.
- `tau_ai_catalog_search(query, out, cap)`: devuelve hasta `cap` modelos
  ordenados por score; con query vacía devuelve el catálogo en orden.

### CLI

`tau models list [query]` filtra el catálogo:

```sh
tau models list            # todos
tau models list claude     # prefijo/substring
tau models list gpt5       # difuso: encuentra gpt-5
```

### RPC

`get_available_models` acepta un `query` opcional y filtra la lista que ya
respeta credenciales/trust:

```json
{"id":"m","type":"get_available_models","query":"sonnet"}
```

Sin `query` el comportamiento es idéntico al anterior.

### Modelos custom

La búsqueda opera sobre el catálogo estático. Los modelos declarados por el
usuario aparecerán cuando se implemente el bloque `providers` de settings
(`TODO.md` punto 1); la API de búsqueda ya está separada para que ese paso solo
tenga que alimentar la lista, sin tocar CLI/RPC.

## Tests

- `test_openai_responses`: 157 checks. Nuevos casos:
  - dos turnos con reasoning + function_call: el segundo request incluye
    `include`, el item `reasoning` con `encrypted_content`, el `function_call`
    con `id`/`call_id` y el `function_call_output` con el `call_id` limpio;
  - backfill de `encrypted_content` desde `response.completed`;
  - historial con tool call sin `fc_*`: no se reenvía razonamiento ni ids.
- `test_model`: 99 checks. Match exacto/prefijo/difuso/ausente, ranking de
  `gpt`, búsqueda con `cap` y query vacía.
- `cli_models_search`, `cli_models_search_fuzzy`, `cli_models_search_empty`.
- `cli_rpc.sh`: `get_available_models` con `query:"faux"` y `query:"zzz"`.

## Verificación

- Debug GCC: 87/87 tests.
- Release GCC: 87/87.
- Clang ASan/UBSan+LSan (`ASAN_OPTIONS=detect_leaks=1`): 87/87.
- `TAU_WITH_LUA=OFF`: 84/84.
- `test_openai_responses`: 157 checks; `test_model`: 99 checks.
- `git diff --check` limpio; sin warnings nuevos.

## Publicación

Commit: `bdda536 feat(ai): replay reasoning items and add fuzzy model search`,
pusheado a `main`. Verificación local completa; falta la confirmación de los
seis jobs de CI.

## Archivos principales

- `src/ai/openai_responses.c`: ids compuestos, firmas, `include`, replay y
  backfill.
- `src/ai/model.c`, `src/ai/model.h`: matching y búsqueda.
- `src/cli/main.c`: `models list [query]`.
- `src/cli/rpc.c`: `query` en `get_available_models`.
- `test/test_openai_responses.c`, `test/test_model.c`, `test/cli_rpc.sh`,
  `test/CMakeLists.txt`.
- `TODO.md`, `PLAN-1.md`, `docs/PORT-PLAN.md`, `README.md`.
