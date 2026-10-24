# RESUMEN-6 - M3 cancelación, transforms y tool results estructurados

Fecha: 2026-10-23
Repositorio: `/home/shifty/AI-DEV/pi-port/tau`
Referencia de origen: `/home/shifty/AI-DEV/pi-port/pi` (commit `42cb822f1`)
Base: `5848cbf`; HEAD al cerrar este resumen: `170b859`

## 1. Alcance

Este bloque cierra tres pendientes de M3:

- Cancelación cooperativa de requests en vuelo, incluidos los streams SSE de
  Anthropic/OpenAI y los streams custom.
- `transform_context` por request, equivalente al `transformContext` de `pi`.
- Tool results con partes ordenadas de texto/imagen, serializadas a ambos
  proveedores y copiadas en profundidad.
- Override secuencial por tool, que fuerza todo el batch a modo secuencial
  incluso con `tool_mode=TAU_AGENT_TOOL_PARALLEL`.
- Normalización de argumentos por tool antes de la validación.

Con esto, el único pendiente funcional de M3 es el overlap real de callbacks de
tools. La API C es síncrona, por lo que los cuerpos de las tools se ejecutan
serialmente aunque el scheduling y el orden de eventos del modo paralelo ya
coincidan con `pi`.

## 2. Commits

- `a7df45f feat: cancel in-flight provider streams on abort`
- `30ed714 feat: add per-request context transforms`
- `170b859 feat: support structured text and image tool results`
- `ef45029 feat: honor per-tool sequential execution mode`
- `c62b790 feat: normalize tool arguments before validation`

## 3. Cancelación en vuelo

Se agregaron `should_abort` y `abort_ctx` a `tau_ai_request` y se propagan a las
opciones de los adaptadores. El agente instala un callback que consulta su flag
de abort.

Comportamiento:

- Los transports y los streams consultan `should_abort` antes y después de cada
  evento SSE.
- Al detectar cancelación, Anthropic/OpenAI emiten un evento de error con
  `TAU_ERR_CANCELED`, detienen el scheduler y no reintentan.
- El agente conserva el mensaje assistant cancelado con
  `stop_reason=aborted` y no ejecuta tools pendientes.
- Un stream custom recibe el mismo callback y puede cortar su propio loop.
- El test de cancelación se dispara desde un evento del agente, no desde el
  prompt, para probar una cancelación realmente en vuelo.

## 4. Transformación de contexto

`tau_agent_config` incorpora:

```c
tau_agent_transform_context_fn transform_context;
void *transform_context_ctx;
```

`transform_context` se invoca una vez por request, después de construir el
request desde el contexto visible y antes de `prepare_request`. El hook puede
filtrar, reordenar o reemplazar `request->messages`; los punteros reemplazados
deben seguir vivos hasta que el stream retorne.

No se agregó `convertToLlm`: el transcript de `tau` ya almacena
`tau_ai_message`, así que la conversión es la identidad. `transform_context`
cubre la etapa de transformación previa al request.

El test dedicado conserva solo el último mensaje de un contexto de varios
mensajes y verifica que el proveedor recibe un único mensaje.

## 5. Tool results estructurados

`tau_agent_tool_result` conserva `text`/`text_len` como resultado plano y agrega
partes ordenadas:

```c
tau_ai_content *parts;
size_t part_len;
size_t part_cap;
```

Helpers nuevos:

- `tau_agent_tool_result_add_text`
- `tau_agent_tool_result_add_image`

Semántica: si `part_len > 0`, las partes reemplazan a `text` para el LLM; el
texto plano sigue disponible para consumidores locales y para el caso sin
partes.

`tau_ai_content` para un tool result ahora tiene partes anidadas de texto o
imagen. Esto permite representar un resultado como una secuencia ordenada:

1. Texto.
2. Imagen.
3. Texto adicional.

Serialización:

- Anthropic: `tool_result.content` es un array de bloques `text`/`image`.
- OpenAI: el mensaje `role:"tool"` usa un array de partes `text`/`image_url`
  con data URL base64.
- `tau_ai_message_copy` copia recursivamente las partes y sus buffers.
- `tau_ai_content_free` libera las partes anidadas.

Los tests cubren el round trip agente → mensaje → proveedor, la copia profunda y
la serialización de ambos adaptadores.

## 6. Modo secuencial por tool

Se separó el modo del batch (`tau_agent_tool_mode`) del override por tool
(`tau_agent_tool_execution_mode`):

```c
typedef enum {
	TAU_AGENT_TOOL_EXEC_INHERIT,
	TAU_AGENT_TOOL_EXEC_SEQUENTIAL,
	TAU_AGENT_TOOL_EXEC_PARALLEL
} tau_agent_tool_execution_mode;
```

Si el agente está en modo paralelo pero alguna tool del batch tiene
`TAU_AGENT_TOOL_EXEC_SEQUENTIAL`, el batch completo se ejecuta secuencialmente.
Esto replica `executionMode: "sequential"` de `pi` y evita que una tool con
requisitos de orden se mezcle con otras en el scheduling paralelo. El default
`TAU_AGENT_TOOL_EXEC_INHERIT` hereda el modo del agente.

También se agregó `prepare_arguments`, que normaliza el JSON antes de la
validación y de `beforeToolCall`. El callback recibe un `tau_str` de salida
propiedad del agente; un buffer vacío significa usar los argumentos originales.
El buffer preparado se libera al terminar el call. Esto replica
`prepareArguments` de `pi` y permite que las coding tools acepten formatos
legacy sin duplicar la normalización en `execute`.

`before_tool_call` recibe un `tau_agent_tool_call *` mutable. El hook puede
reemplazar `call->arguments_json` para cambiar lo que recibe `execute`; el
reemplazo no se revalida, igual que `pi`. El puntero debe seguir vivo hasta que
`execute` retorne.

## 7. Archivos

Modificados:

- `src/ai/types.[ch]`: partes anidadas de tool result y copia profunda.
- `src/ai/anthropic.c`: cancelación SSE y bloques estructurados.
- `src/ai/openai.c`: cancelación SSE y partes estructuradas.
- `src/ai/provider.c`: propagación de los campos de cancelación.
- `src/agent/types.[ch]`: hooks, partes de tool result, helpers, modo de
  ejecución por tool y `prepare_arguments`.
- `src/agent/loop.c`: cancelación, `transform_context`, conversión de results,
  batch secuencial forzado por tool y normalización de argumentos.
- `test/test_agent.c`: cancelación, transform, tool results estructurados, modo
  secuencial por tool y `prepare_arguments`.
- `test/test_ai_types.c`: copia profunda de partes anidadas.
- `test/test_anthropic.c` y `test/test_openai.c`: request y cancelación.
- `README.md`, `PLAN-1.md`, `docs/PORT-PLAN.md`, `RESUMEN-5.md`.

Nuevo:

- `RESUMEN-6.md`.

## 8. Verificación

Se ejecutaron las cuatro configuraciones:

```sh
cmake --build build -j4
ctest --test-dir build --output-on-failure

cmake --build build-release -j4
ctest --test-dir build-release --output-on-failure

cmake --build build-clang -j4
ctest --test-dir build-clang --output-on-failure

cmake --build build-san -j4
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-san --output-on-failure
```

Resultado: **36/36** en Debug GCC, Release GCC, Debug Clang y
ASan/UBSan+LSan.

Conteos actuales:

- `test_agent`: **373 checks**.
- `test_ai_types`: **128 checks**.

Todos los tests usan solo `127.0.0.1` y no acceden a red externa.

## 9. Pendientes y siguiente paso

Pendientes de M3:

- Overlap real de ejecución de tools. El scheduling y el orden de eventos ya son
  compatibles con `pi`, pero los callbacks C síncronos se serializan. Hay dos
  opciones: introducir una API asíncrona de tools o documentar la divergencia
  como limitación consciente.
- Portar los escenarios restantes de `packages/agent/test/agent-loop.test.ts`
  que no dependan de una API asíncrona.

Siguiente paso recomendado: documentar la divergencia de overlap o implementar
la API asíncrona, terminar de portar los escenarios restantes y cerrar M3 antes
de iniciar M4 (`--mode json`, sesiones y coding core).
