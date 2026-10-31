# M5 - Concurrencia real y paridad opcional

Fecha: 2026-10-27
Estado: fases 1, 2 y 3 completadas; M5 cerrado para el alcance inicial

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
| `abort_bash` | Marca el flag compartido que consulta el proceso en curso; `bash` mata el grupo de procesos y responde con `cancelled:true`. |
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

## 3. Fase 2 - Paridad de `bash`

Estado: completada.

Objetivo: acercar `bash` a `pi` sin cambiar el contrato de las tools.

1. **Entrada de sesión `bashExecution`**
   - Campos: `command`, `output`, `exitCode`, `cancelled`, `truncated`,
     `fullOutputPath`, `timestamp`, `excludeFromContext`.
   - Serialización JSONL compatible con `pi` (`type:"message"` con
     `message.role:"bashExecution"`).
   - `convertToLlm`: un `bashExecution` no excluido se proyecta como mensaje
     `user` con el texto formateado; el excluido se omite del contexto.
   - `get_messages` devuelve el array crudo, incluidas las entradas excluidas.
2. **Eventos**
   - `bash_execution_update` con `id` y `delta` sanitizado durante la ejecución.
   - No hay `bash_execution_end` separado: `pi` tampoco lo emite; la respuesta
     `bash` contiene `exitCode`, `cancelled`, `truncated` y `fullOutputPath`.
3. **Abort real**
   - `abort_bash` se detecta en el hilo lector y activa un flag protegido por
     mutex que consulta el runner cada ~100 ms.
   - El proceso se cancela con `SIGKILL` al grupo; se conserva la salida parcial
     y el resultado queda con `cancelled:true` y sin `exitCode`.
4. **Buffer rodante**
   - Se mantiene en memoria una ventana de las últimas 2000 líneas/50 KiB.
   - Al detectar truncado, la salida completa se escribe de forma perezosa a un
     archivo temporal expuesto como `fullOutputPath`.
   - `tau_proc_run_stream()` entrega chunks combinados de stdout/stderr y
     permite cancelar sin acumular toda la salida en memoria.

Pruebas: `test_bash_exec` cubre streaming, cancelación y truncado;
`test_session` cubre persistencia, proyección y JSON crudo; `cli_rpc` cubre
eventos, `get_messages` y `excludeFromContext`; `rpc_bash_abort.py` prueba el
abort real y `rpc_bash_context.py` verifica que el texto incluido llega al
provider y el excluido no.

## 4. Fase 3 - Paridad de HTML

Estado: completada.

Objetivo: que `export_html` se parezca al export de `pi` sin depender de
recursos externos.

Entregables realizados:

1. Template autocontenido con CSS/JS inline y tema claro/oscuro persistido en
   `localStorage`; el tema inicial respeta `prefers-color-scheme`.
2. Render de Markdown server-side para mensajes, thinking, compaction y branch
   summary: encabezados, énfasis, tachado, código inline, bloques cercados,
   listas, citas, enlaces, reglas horizontales y código indentado.
3. Metadatos de sesión, modelos y tools usados, con conteos de mensajes, tool
   calls, ejecuciones bash, compactaciones y entradas.
4. Renderers por tool (`bash`, `read`, `write`, `edit`, `ls`, `find`, `grep`) y
   fallback con argumentos JSON crudos.
5. Tarjetas `bashExecution` con comando, salida, estado, truncado, ruta de
   salida completa y badge de exclusión de contexto; eventos de model/thinking
   change y branch summary.
6. `test_export_html` cubre 116 checks: Markdown, temas, metadatos, renderers,
   tool results, `bashExecution` y ausencia de `<script src>`/stylesheet
   externos. `tau_export_html()` no referencia ningún recurso externo.

Ver `RESUMEN-37.md` para el detalle de implementación y verificación.

## 5. Riesgos y mitigaciones

- **Crecimiento de la cola de entrada**: si el productor escribe más rápido que
  el agente, las líneas quedan en memoria. Es una cola dinámica sin límite
  explícito; el cierre marca la cola como cerrada y hace `join` del lector.
  La cola de stdout sí está acotada a 16 MiB y un hilo escritor la drena; si se
  llena, el productor recibe `TAU_ERR_AGAIN` en vez de bloquearse.
- **Condiciones de carrera**: el agente/sesión nunca salen del hilo principal.
  Las colas de entrada/salida, sus flags de cierre y el callback de fallo del
  writer son los únicos objetos compartidos.
- **Respuestas fuera de orden**: los comandos de control se ejecutan al vuelo;
  los demás se difieren. Se documenta y se prueba el orden de los controles.
- **`bash` largo**: `abort_bash` se aplica en la siguiente consulta del flag
  (hasta ~100 ms) y mata el grupo de procesos; no hay espera de `SIGTERM`.
- **macOS**: `pthread` y `poll` son POSIX; CI macOS valida compilación y tests.

## 6. Criterio de cierre de M5

M5 se considera cerrado cuando:

- `steer`, `follow_up`, `abort` y `clear_queue` funcionan durante un prompt.
- `prompt` con `streamingBehavior` se encola; sin él se difiere (divergencia
  deliberada con pi, documentada arriba).
- `pendingMessageCount` refleja las colas RPC; `get_state.isStreaming` se
  publica, aunque las lecturas enviadas durante el run se difieren.
- La matriz de cinco builds y macOS pasan (66/66 con Python 3).
- Las fases 2 (bash) y 3 (HTML) están cerradas y documentadas en
  `RESUMEN-36.md` y `RESUMEN-37.md`.
- `get_state.messageCount` comparte la proyección de `get_messages`
  (`RESUMEN-38.md`).
- Queda como follow-up opcional la ampliación de la API C y la proyección de
  `branch_summary`/`custom_message`; no bloquea el cierre de M5
  non-interactive.
