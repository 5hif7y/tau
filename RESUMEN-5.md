# RESUMEN-5 - M3 agent core, primera pasada

Fecha: 2026-10-23
Repositorio: `/home/shifty/AI-DEV/pi-port/tau`
Referencia de origen: `/home/shifty/AI-DEV/pi-port/pi` (commit `42cb822f1`)
Base: `dfa2799` (`docs: add RESUMEN-3 for M2 continuation`)

## 1. Alcance

Este bloque implementa la primera pasada de M3:

- Tipos propios del agente (`AgentMessage`, tools, resultados, eventos y hooks).
- `Agent` opaco con transcript, colas, abort y accessors.
- Loop de streaming contra el proveedor, con tool calls, steering, follow-up,
  hooks y eventos.
- `continue` con drenaje de colas, igual que el comportamiento por defecto de
  `pi`.
- Scheduling secuencial y paralelo; el modo paralelo respeta el orden de
  eventos de `pi` y serializa los callbacks C síncronos.
- Hooks `transform_context` (filtra/reordena el contexto por request),
  `prepare_request` (por request) y `prepare_next_turn` (mensajes,
  modelo/thinking, tools y contexto persistentes).
- Soporte de declaraciones de tools en `tau_ai_request` y copia profunda de
  mensajes para retenerlos fuera de los callbacks transitorios.
- Cancelación cooperativa de requests en vuelo mediante
  `tau_ai_request.should_abort`.
- Tool results con partes ordenadas de texto/imagen, serializadas por Anthropic
  y OpenAI.
- Tests deterministas con el proveedor `faux`.

M3 no queda cerrado: el overlap real de callbacks queda pendiente. No hay
`convertToLlm` porque el transcript ya almacena `tau_ai_message`;
`transform_context` cubre la transformación previa al request.

## 2. Archivos

Nuevos:

- `src/agent/types.[ch]`: roles, tool call/result, configuración, eventos,
  hooks y nombres de eventos.
- `src/agent/agent.[ch]`: API pública del agente y helpers de tool result.
- `src/agent/loop.[ch]`: loop principal y continuación.
- `src/agent/internal.h`: estado interno y funciones compartidas entre
  `agent.c` y `loop.c`.
- `test/test_agent.c`: 308 checks del loop, herramientas, colas, hooks y abort.

Modificados:

- `src/ai/types.[ch]`: `tau_ai_message_copy` y ownership de contenido.
- `src/ai/anthropic.c`: serialización de `tools` como `input_schema`.
- `src/ai/openai.c`: serialización de `tools` como `function.parameters`.
- `test/test_anthropic.c` y `test/test_openai.c`: aserciones del request con
  tools.
- `CMakeLists.txt`, `test/CMakeLists.txt`, `docs/PORT-PLAN.md`, `PLAN-1.md`,
  `README.md`, `RESUMEN-4.md`.

## 3. API y estado

`tau_agent` es opaco. `tau_agent_config` contiene:

- Proveedor, `base_url`, `api_key`, `model` y `system_prompt`.
- Array de tools y modo de ejecución.
- Modos de cola de steering y follow-up.
- Override opcional de stream (`stream`/`stream_userdata`).
- `max_tokens`, temperatura, thinking, timeout y retries.
- Hooks `before_tool_call`, `after_tool_call`, `finish_turn`,
  `prepare_request` y `prepare_next_turn`.
- Callback de eventos y contexto.

`tau_agent_new` copia strings y metadatos de tools; el llamador conserva la
propiedad de la configuración original. El struct del provider, los callbacks y
sus `userdata` deben vivir mientras viva el agente. `tau_agent_free` libera el
transcript, las colas y las copias internas.

El transcript es de solo lectura mediante `tau_agent_messages` y
`tau_agent_message_count`. Los punteros de eventos son transitorios: solo son
válidos durante el callback. Para retener un mensaje hay que usar
`tau_ai_message_copy`.

API principal:

- `tau_agent_prompt` y `tau_agent_prompt_message`.
- `tau_agent_continue`.
- `tau_agent_steer` y `tau_agent_follow_up`.
- `tau_agent_abort`, `tau_agent_aborted`, `tau_agent_is_streaming`.
- `tau_agent_tool_update`.
- `tau_agent_error` y `tau_agent_config_get`.

## 4. Loop y eventos

El orden base es:

1. `agent_start`.
2. `turn_start`.
3. `message_start`/`message_end` de cada prompt pendiente.
4. Mensajes del proveedor con `message_start`, `message_update` (evento AI
   original) y `message_end`.
5. `tool_execution_start`, updates opcionales, `tool_execution_end` y mensajes
   de tool result.
6. `turn_end`.
7. `agent_end` cuando termina el run.

Se implementan:

- `stop_reason=tool_call` con ejecución de tools.
- En modo paralelo: primero se preparan todos los calls (emitiendo `start` y
  los `end` de results inmediatos), luego se ejecutan los calls preparados y
  finalmente se agregan los mensajes de result en orden de call. El caso de
  test produce la secuencia de eventos de tools `SSESEE`.
- `transform_context` se invoca antes de `prepare_request` y puede filtrar,
  reordenar o reemplazar los mensajes visibles al proveedor para ese request.
  `prepare_request` se invoca después y puede ajustar modelo, mensajes, tools,
  system prompt, API key y sampling para ese request.
- `prepare_next_turn` se invoca antes del siguiente turno, copia los mensajes
  devueltos al transcript, reemplaza modelo/thinking/tools/contexto de forma
  persistente y emite los eventos; luego se hace el poll de steering si no
  había mensajes pendientes, como `pi`. El contexto reemplazado se usa en los
  requests sin borrar el transcript público.
- `stop_reason=length` sin ejecutar tools.
- Errores del proveedor como mensaje assistant con `stop_reason=error`.
- Hooks `finish_turn` con `default`, `continue` y `end`, incluso cuando el
  proveedor falla.
- Abort que marca `stop_reason=aborted` y evita ejecutar tools pendientes.
- Cancelación en vuelo: `tau_ai_request.should_abort` se consulta antes y
  después de cada evento SSE; Anthropic/OpenAI emiten `canceled`, detienen el
  scheduler y no reintentan. Un stream custom puede usar el mismo callback.
- Tests de cancelación en `test_agent`, `test_anthropic` y `test_openai`.
- Tool results estructurados: `tau_agent_tool_result_add_text` y
  `tau_agent_tool_result_add_image` agregan partes ordenadas; los adaptadores
  las serializan y `tau_ai_message_copy` las copia en profundidad.
- Steering inyectado antes del siguiente turno.
- Follow-up inyectado después de que el turno termina sin más tools.
- Rechazo de `continue` con transcript vacío, solo-system o último mensaje del
  asistente sin colas.

`tau_agent_continue` replica el caso especial de `pi`: si el último mensaje es
del asistente y hay steering o follow-up en cola, drena primero steering y
luego follow-up y ejecuta un nuevo run. Cuando el prompt viene de steering, se
omite el poll inicial de steering para no inyectar otra vez mensajes que
pertenecen al siguiente turno.

## 5. Tools y hooks

Hay dos modos. `TAU_AGENT_TOOL_SEQUENTIAL` completa cada call antes de empezar
la siguiente. `TAU_AGENT_TOOL_PARALLEL` sigue el scheduling de `pi`: prepara
todos los calls primero y luego ejecuta los preparados. Como la API C es
síncrona, los cuerpos de las tools se ejecutan uno por uno; el orden de eventos
sí coincide con el modo paralelo de `pi` (el test dedicado espera `SSESEE`).

Preparación y ejecución de cada tool call:

1. Se emite `tool_execution_start`.
2. Se busca por nombre. Si no existe, se genera un result de error.
3. Se valida que `arguments_json` sea un objeto JSON.
4. Se valida el schema de primer nivel: `required` y tipos `object`, `array`,
   `string`, `number`, `integer`, `boolean` y `null`.
5. Se llama `before_tool_call`; puede bloquear o terminar.
6. Se ejecuta el callback síncrono de la tool.
7. Se llama `after_tool_call`; puede reemplazar texto, detalles, usage,
   `is_error` o `terminate`.
8. Se emite `tool_execution_end` y se agrega un mensaje de tool result.

Al agregar el assistant al transcript se reserva capacidad para todos sus tool
results. Así los appends no invalidan los punteros al assistant ni a sus calls
durante el batch.

`tau_agent_tool_update` permite emitir `tool_execution_update` durante una tool
que todavía se está ejecutando.

Los resultados actuales son texto más `details_json` retenido localmente. El
proveedor recibe solo el texto y el flag de error; no se serializan detalles
estructurados ni imágenes.

## 6. Declaraciones de tools y copia de mensajes

`tau_ai_request.tools` se agregó para que ambos adaptadores puedan declarar
tools:

- Anthropic: `{name, description, input_schema}`.
- OpenAI: `{type:"function", function:{name, description, parameters}}`.

Los adaptadores omiten tools sin nombre o sin schema válido y conservan los
strings tal como los provee el llamador durante el request.

`tau_ai_message_copy` hace copia profunda de contenido, tool calls, usage y
metadatos. Es obligatoria para guardar un mensaje recibido en un evento del
agente, porque esos punteros dejan de ser válidos al volver del callback.

## 7. Tests

`test/test_agent.c` cubre:

- Texto simple con secuencia exacta de eventos.
- Configuración de tools inválida (sin nombre o sin `execute`) rechazada.
- Tool call seguido de texto en un segundo request.
- Steering con modo `all` y modo default `one-at-a-time`.
- Follow-up después de un turno.
- `continue` con steering encolado.
- Scheduling paralelo con orden de eventos `SSESEE` y results en orden de call.
- `prepare_request` ajustando modelo, prompt, thinking y max tokens del request.
- `prepare_next_turn` agregando un mensaje y reemplazando modelo/thinking/tools
  antes del siguiente turno, incluido el rechazo de un modelo vacío.
- `prepare_next_turn` reemplazando el contexto visible al proveedor sin borrar
  el transcript público, incluyendo mensajes preparados después del reemplazo.
- Tool desconocida.
- Argumentos que no son JSON válido.
- Argumento requerido faltante.
- `before_tool_call` bloqueante.
- `after_tool_call` con override.
- Abort antes de ejecutar una tool.
- Error del proveedor con mensaje final.
- Error del proveedor sin mensaje final, tomando el texto de `event->error`.
- `finish_turn` con `end`.
- Helpers de tool result.

También se agregaron aserciones en `test_anthropic` y `test_openai` para
verificar la serialización de tools en el request.

## 8. Verificación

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
ASan/UBSan+LSan. `test_agent` reporta **308 checks**. Los tests usan solo
`127.0.0.1` y no acceden a red externa.

## 9. Pendientes y siguiente paso

Pendientes de M3:

- Overlap real de ejecución de tools; el scheduling y orden de eventos ya son
  compatibles, pero los callbacks síncronos se serializan.
- Portar los escenarios restantes de `packages/agent/test/agent-loop.test.ts`
  que dependan de esos hooks.

Siguiente paso recomendado: portar el resto de escenarios de M3 y documentar
el overlap de callbacks como divergencia de la API síncrona antes de iniciar M4
(`--mode json`, sesiones y coding core).
