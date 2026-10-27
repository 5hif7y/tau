# M5 - Concurrencia real y paridad opcional

Fecha: 2026-10-27
Estado: fase 1 completada; fases 2 y 3 pendientes (paridad opcional)

Este documento fija el cambio de diseño para cerrar M5. Hasta ahora el bucle RPC
era estrictamente síncrono: mientras `prompt` corría, `tau` no leía stdin, así
que `steer`, `follow_up`, `abort`, `clear_queue` y `abort_bash` sólo funcionaban
en idle. El objetivo es procesar esos comandos durante un prompt sin romper el
modelo de un solo dueño para el agente y la sesión.

## 1. Arquitectura de concurrencia

Se separan dos responsabilidades:

1. **Hilo lector de stdin**: lee bytes, parte líneas JSONL y las encola en una
   cola dinámica protegida. No toca el agente, la sesión, el modelo ni stdout.
2. **Hilo principal**: sigue siendo el único dueño del agente, la sesión, los
   providers, las tools y stdout. Ejecuta `prompt` de forma síncrona.

El hilo lector sólo hace `poll()` + `read()` + `push` a una cola protegida por
mutex/cond. El hilo principal consume la cola con `pop` bloqueante en idle y con
`try_pop` no bloqueante desde el callback de eventos del agente. La cola no
impone backpressure por sí misma: stdin se sigue leyendo y las líneas no
procesadas quedan en memoria. El backpressure efectivo sigue siendo el pipe de
stdout, que bloquea al hilo principal cuando el consumidor no lee.

```
cliente RPC
   │  JSONL
   ▼
[ hilo lector ]──cola de líneas──▶[ hilo principal ]
   poll/read                         pop / try_pop
                                     ├─ idle: dispatch completo
                                     └─ prompt: dispatch de control
```

### 1.1. Reglas de propiedad

- Sólo el hilo principal modifica `tau_agent`, `tau_session`, `tau_rpc_runtime`,
  las colas de steering/follow-up y los providers.
- Sólo el hilo principal escribe en stdout. No hay dos escritores.
- La cola de líneas y el flag de cierre son los únicos objetos compartidos; se
  protegen con `tau_mutex`/`tau_cond` de `src/platform/thread.h`.
- El callback de eventos del agente puede drenar la cola y ejecutar comandos de
  control porque corre en el hilo principal.
- Los comandos que no son de control se guardan en una cola de diferidos y se
  ejecutan en orden después de que termine el prompt.

### 1.2. Comandos durante un prompt

| Comando | Comportamiento durante `prompt` |
| --- | --- |
| `abort` | `tau_agent_abort()` en el siguiente límite de evento; `agent_settled` con `aborted:true`. |
| `steer` | Expande skills/templates, encola en el agente, responde `queued`, emite `queue_update`. |
| `follow_up` | Igual que `steer`, en la cola de follow-up. |
| `clear_queue` | Vacía colas RPC y colas del agente, responde con los textos y emite `queue_update`. |
| `abort_bash` | Se acepta; el abort real de `bash` queda para la fase de paridad. |
| `prompt` con `streamingBehavior` | Se encola como steer/follow-up y responde `queued`. |
| `prompt` sin `streamingBehavior` | Se difiere y arranca después de que el run actual termine. |
| Cualquier otro comando (`get_state`, `get_messages`, `set_model`, `bash`, etc.) | Se difiere hasta después del prompt para conservar el orden de las respuestas. |

`queue_update` se emite al encolar y cuando un `message_start` de rol `user`
consume el mensaje correspondiente. La comparación se hace por texto expandido.

**Divergencia deliberada con pi:** pi rechaza un `prompt` sin
`streamingBehavior` mientras el agente está ocupado. `tau` lo difiere para que
un lote de comandos enviado por stdin mantenga el orden secuencial histórico.
Los clientes que necesiten el encolado explícito usan `streamingBehavior:
"steer"` o `"followUp"`. Los comandos de lectura también se difieren; por eso
`get_state.isStreaming` se publica, pero no se observa normalmente desde un
comando enviado durante el run.

Los controles se drenan en cada callback de evento del agente. Si el provider
todavía no envió el primer byte de la respuesta HTTP, no hay evento y el
control espera; una vez que el stream SSE emite `message_start`/`message_update`,
`abort` y los encolados se aplican en el siguiente evento. Esto es suficiente
para providers reales, que streamean, y evita compartir el agente entre hilos.

### 1.3. Cierre y señales

- `SIGINT`/`SIGTERM`/`SIGHUP` siguen usando el flag `sig_atomic_t`.
- El hilo lector usa `poll()` con timeout corto para poder observar el flag.
- El hilo principal, al volver de un evento, comprueba el flag y aborta el
  agente para no esperar a que termine un stream largo.
- Al salir, se marca la cola como cerrada, se hace `join` del lector y se liberan
  las líneas pendientes. Un EOF normal se procesa después de las líneas ya
  encoladas.

## 2. Fase 1 - Concurrencia de control

Estado: completada.

Entregables realizados:

- `src/platform/thread.h` y `src/platform/posix/thread.c` con mutex,
  condición, hilo y join; `Threads::Threads` en CMake.
- Cola de líneas RPC con lector dedicado (`poll()` + `read()`), cola de
  diferidos y cierre por EOF/señal.
- `rpc_event_output` con acceso a la cola, al agente activo y al estado RPC.
- Drenaje de comandos de control desde el callback de eventos.
- `tau_agent_clear_queues()` para `clear_queue` durante el run.
- `rpc_state.streaming` para `get_state.isStreaming`.
- Prueba `test/rpc_concurrency.py`: servidor HTTP local con SSE pausado que
  verifica `steer`, `follow_up`, `clear_queue`, `abort`, `prompt` con
  `streamingBehavior` y el diferido de un `prompt` sin comportamiento.
- Actualización de `README.md`, `PLAN-1.md`, `docs/PORT-PLAN.md` y
  `RESUMEN-35.md`.

## 3. Fase 2 - Paridad opcional de `bash`

Objetivo: acercar `bash` a `pi` sin cambiar el contrato de las tools.

1. **Entrada de sesión `bashExecution`**
   - Campos: `command`, `output`, `exitCode`, `cancelled`, `truncated`,
     `fullOutputPath`, `timestamp`, `excludeFromContext`.
   - Serialización JSONL compatible con `pi`.
   - `convertToLlm`: un `bashExecution` no excluido se proyecta como mensaje
     `user` con el texto formateado; excluido se omite.
2. **Eventos**
   - `bash_execution_update` durante la ejecución con salida incremental.
   - `bash_execution_end` con `exitCode`, `cancelled`, `truncated` y ruta del
     archivo completo.
3. **Abort real**
   - `abort_bash` durante un `bash` en curso.
   - Cancelación de proceso: `SIGTERM`, espera acotada, `SIGKILL` de respaldo.
   - Resultado `cancelled:true` y salida parcial.
4. **Buffer rodante**
   - Mantener en memoria una ventana de las últimas N líneas/bytes.
   - Escribir el resto a un archivo temporal para `fullOutputPath`.
   - No acumular toda la salida en memoria.

Pruebas: `test_bash_exec` para cancelación/truncado, `cli_rpc` para eventos y
`get_messages` con `bashExecution`, y un test de regresión para
`excludeFromContext`.

## 4. Fase 3 - Paridad opcional de HTML

Objetivo: que `export_html` se parezca al export de `pi`.

1. Template autocontenido con CSS/JS y tema claro/oscuro.
2. Render de Markdown para mensajes, thinking y resultados de tools.
3. Metadatos de system prompt, tools, modelo y sesión.
4. Renderers por tool (`bash`, `read`, `write`, `edit`, `ls`, `find`, `grep`).
5. Entradas `bashExecution`, compaction y branch summary.
6. Pruebas de snapshot mínimas y verificación de que el HTML no referencia
   recursos externos.

## 5. Riesgos y mitigaciones

- **Crecimiento de la cola de entrada**: si el productor escribe más rápido que
  el agente, las líneas quedan en memoria. Es una cola dinámica sin límite
  explícito; el cierre marca la cola como cerrada y hace `join` del lector. El
  backpressure de stdout sigue bloqueando al hilo principal.
- **Condiciones de carrera**: el agente/sesión nunca salen del hilo principal.
  La cola y el flag de cierre son los únicos objetos compartidos.
- **Respuestas fuera de orden**: los comandos de control se ejecutan al vuelo;
  los demás se difieren. Se documenta y se prueba el orden de los controles.
- **`bash` largo**: `abort_bash` no puede interrumpir hasta la fase 2; se
  documenta como divergencia temporal.
- **macOS**: `pthread` y `poll` son POSIX; CI macOS valida compilación y tests.

## 6. Criterio de cierre de M5

M5 se considera cerrado cuando:

- `steer`, `follow_up`, `abort` y `clear_queue` funcionan durante un prompt.
- `prompt` con `streamingBehavior` se encola; sin él se difiere (divergencia
  deliberada con pi, documentada arriba).
- `pendingMessageCount` refleja las colas RPC; `get_state.isStreaming` se
  publica, aunque las lecturas enviadas durante el run se difieren.
- La matriz de cinco builds y macOS pasan.
- Las fases 2 y 3 quedan documentadas como paridad opcional, con sus pendientes
  explícitos si no se implementan en esta iteración.
