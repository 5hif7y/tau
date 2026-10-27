# Resumen 35 - Concurrencia de control en RPC

Fecha: 2026-10-27

## Objetivo

Cerrar el pendiente de concurrencia real del bucle RPC: mientras un `prompt`
está en curso, `tau` debe seguir leyendo stdin y atender `steer`, `follow_up`,
`abort`, `clear_queue` y `prompt` con `streamingBehavior`, sin compartir el
agente, la sesión, los providers ni stdout entre hilos.

## Arquitectura

Se separaron dos responsabilidades:

- **Hilo lector de stdin**: hace `poll()` + `read()`, parte líneas JSONL y las
  encola en una cola protegida por mutex/cond. No toca el agente, la sesión, el
  modelo ni stdout.
- **Hilo principal**: sigue siendo el único dueño del agente, la sesión, los
  providers, las tools y stdout. Ejecuta el prompt de forma síncrona.

El hilo principal consume la cola con `pop` bloqueante en idle y con `try_pop`
no bloqueante desde el callback de eventos del agente. Los comandos de control
se ejecutan en ese callback; los demás se guardan en una cola de diferidos y se
procesan en orden cuando el run termina.

La cola de entrada es dinámica: stdin se sigue leyendo aunque el agente esté
ocupado. El backpressure efectivo sigue siendo el pipe de stdout, que bloquea al
hilo principal cuando el consumidor no lee.

## Semántica durante un prompt

| Comando | Comportamiento |
| --- | --- |
| `abort` | `tau_agent_abort()` en el siguiente límite de evento; `agent_settled` con `aborted:true`. |
| `steer` | Expande skills/templates, encola en el agente, responde `queued` y emite `queue_update`. |
| `follow_up` | Igual que `steer`, en la cola de follow-up. |
| `clear_queue` | Vacía las colas RPC y las del agente; responde con los textos y emite `queue_update`. |
| `prompt` con `streamingBehavior` | Se encola como steer/follow-up y responde `queued`. |
| `prompt` sin `streamingBehavior` | Se difiere y arranca después del run actual. |
| Cualquier otro comando | Se difiere hasta después del prompt para conservar el orden. |

`queue_update` se emite al encolar y cuando un `message_start` de rol `user`
consume el mensaje correspondiente. La comparación se hace por el texto
expandido.

Los controles se drenan en cada callback de evento del agente. Si el provider
todavía no envió el primer byte de la respuesta HTTP, no hay evento y el control
espera; una vez que el stream SSE emite `message_start`/`message_update`, el
abort y los encolados se aplican en el siguiente evento.

## Divergencia deliberada con pi

`pi` rechaza un `prompt` sin `streamingBehavior` mientras el agente está
ocupado. `tau` lo difiere para que un lote de comandos enviado por stdin
mantenga el orden secuencial histórico. Los clientes que necesiten el encolado
explícito usan `streamingBehavior:"steer"` o `"followUp"`.

Las lecturas (`get_state`, `get_messages`, etc.) también se difieren. Por eso
`get_state.isStreaming` se publica, pero normalmente no se observa desde un
comando enviado durante el run.

## Cambios

- `src/platform/thread.h` y `src/platform/posix/thread.c`: mutex, condición,
  hilo y join sobre pthreads.
- `CMakeLists.txt`: `find_package(Threads REQUIRED)` y enlace de
  `Threads::Threads` a `tau_core`.
- `src/agent/agent.[ch]`: `tau_agent_clear_queues()` para vaciar las colas de
  steering/follow-up desde `clear_queue` durante un run.
- `src/cli/rpc.c`: lector de stdin, cola de líneas, cola de diferidos, drenaje
  de controles desde el callback de eventos, `rpc_state.streaming`, `isStreaming`
  real y consumo de `queue_update` en `message_start`.
- `test/rpc_concurrency.py`: servidor HTTP local con SSE pausado que prueba
  `steer`, `follow_up`, `clear_queue`, `abort`, `prompt` con
  `streamingBehavior` y el diferido de un `prompt` sin comportamiento.
- `test/CMakeLists.txt`: registra `cli_rpc_concurrency` cuando hay Python 3.
- `test/cli_rpc.sh`: el flujo básico consulta la sesión persistida después de
  `agent_settled`, porque las lecturas enviadas durante el prompt se difieren.

## Verificación

- Cinco matrices locales en 64/64: Debug GCC, Release GCC, Debug Clang,
  GCC ASan/UBSan+LSan y Clang ASan/UBSan+LSan. Incluyen `cli_rpc`,
  `cli_rpc_python` y `cli_rpc_concurrency`.
- `test_agent` cubre `tau_agent_clear_queues()` y pasa 401 checks.
- `cli_rpc_concurrency` usa sólo `127.0.0.1`, un servidor HTTP/SSE local y un
  modelo OpenAI apuntado a ese servidor; no usa red externa.
- La prueba espera un `message_start` de rol `assistant` antes de enviar los
  controles. Así evita que un `steer` llegue antes de la primera petición del
  provider y se mezcle con el turno inicial en builds lentos (sanitizers).
- La prueba cubre:
  - `steer` durante el stream y su entrega en el siguiente turno.
  - `follow_up` durante el stream.
  - `clear_queue` antes de que el mensaje se inyecte.
  - `abort` durante el stream y `agent_settled` abortado.
  - `prompt` con `streamingBehavior:"followUp"`.
  - `prompt` sin comportamiento diferido hasta después del run.
- CI macOS valida la compilación y la suite completa en el commit de este
  resumen.

## Límites

- El abort no interrumpe la espera inicial de HTTP si el provider todavía no
  envió ningún evento SSE; se aplica en el siguiente evento. Los providers
  reales streamean, así que la ventana es corta.
- La cola de entrada no tiene un límite explícito. Un productor mucho más
  rápido que el agente puede hacer crecer la memoria; el backpressure de stdout
  sigue existiendo.
- `abort_bash` sigue siendo un no-op hasta la fase 2 de paridad.

## Próximos pasos

1. Paridad opcional de `bash`: `bashExecution`, `bash_execution_update`, abort
   real y buffer rodante.
2. Paridad opcional de HTML: template/JS, temas, Markdown y renderers.
3. Ampliar la API C con steering/follow-up y acceso tipado a mensajes.
