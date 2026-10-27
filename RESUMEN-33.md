# Resumen 33 - Cola de steering/follow-up en RPC idle

Fecha: 2026-10-27

## Objetivo

Cerrar la parte de `steer`, `follow_up` y `clear_queue` que no depende de
concurrencia real: aceptar entradas mientras el bucle RPC está idle, mantenerlas
para el siguiente `prompt`, exponer su estado y descartarlas al cambiar de
sesión.

## Cambios

- `rpc_state` mantiene dos `tau_vec` de `tau_str` con las entradas expandidas de
  `steer` y `follow_up`.
- `steer`/`follow_up` en idle responden
  `{"disposition":"queued"}` en vez de error. Las entradas se expanden con las
  mismas reglas que `prompt` (skills y prompt templates).
- Cada cambio de cola emite un evento `queue_update` con las listas `steering` y
  `followUp`, como `pi`.
- `clear_queue` devuelve y vacía ambas listas. El evento `queue_update` se emite
  antes de la respuesta.
- `get_state.pendingMessageCount` suma las dos colas.
- Antes de ejecutar el siguiente `prompt`, las entradas se transfieren al agente
  como mensajes `user`: primero steering y después follow-up. El agente las
  entrega en el mismo orden que `pi` (steering antes del primer turno del LLM,
  follow-up al terminar los turnos/tools).
- `new_session`, `switch_session`, `fork` y `clone` vacían las colas idle para
  no arrastrar entradas a la sesión nueva.
- `steer`/`follow_up` siguen rechazando imágenes y mensajes vacíos. Durante un
  prompt en curso el bucle sigue siendo síncrono y no lee comandos nuevos; esa
  concurrencia queda pendiente.

## Verificación

- `cli_rpc` cubre:
  - `pendingMessageCount` antes y después de encolar;
  - eventos `queue_update`;
  - respuesta `queued` y expansión de un prompt template encolado;
  - `clear_queue` con listas no vacías y su vaciado;
  - entrega de steering/follow-up en el siguiente `prompt`;
  - descarte de la cola al crear una sesión nueva;
  - errores de mensaje vacío e imágenes.
- Los 63 tests pasan en Debug GCC, Release GCC, Debug Clang, GCC
  ASan/UBSan+LSan y Clang ASan/UBSan+LSan.
- La verificación macOS queda cubierta por el mismo test en CI.

## Límites

- No hay concurrencia real: `steer`/`follow_up`/`abort` durante un prompt no se
  procesan hasta que el run termina.
- Si el agente falla después de transferir las colas, las entradas ya se
  consideran consumidas. Es una divergencia aceptada del caso de error.
- El evento `queue_update` no se emite al vaciar las colas por cambio de sesión.

## Próximos pasos

1. Concurrencia real de `steer`/`follow_up`/`abort` durante un prompt y
   backpressure explícito.
2. Paridad opcional de `bashExecution`/`bash_execution_update`/abort real.
3. Paridad opcional de HTML (template, temas, Markdown, renderers).
