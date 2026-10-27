# Resumen 36 - Paridad de `bashExecution` en RPC

Fecha: 2026-10-27

## Objetivo

Cerrar la paridad opcional de `bash` con `pi`: registrar cada ejecución RPC en
la sesión como un mensaje `bashExecution`, emitir salida incremental, respetar
`excludeFromContext` al construir el contexto del modelo y permitir que
`abort_bash` cancele un comando en curso.

## Cambios

- `src/platform/proc.[ch]` y `src/platform/posix/proc.c`:
  `tau_proc_run_stream()` entrega chunks combinados de stdout/stderr, consulta
  un callback de aborto cada ~100 ms y mata el grupo de procesos al cancelar.
  `tau_proc_run()` conserva su contrato y comparte la misma implementación.
- `src/coding/bash_exec.[ch]`: `tau_bash_execute_ex()` acepta callbacks de
  salida y aborto. La salida se sanitiza en streaming (ANSI, controles, CR y
  UTF-8 inválido), se mantiene una ventana rodante de 2000 líneas/50 KiB y la
  salida completa se escribe de forma perezosa a un temporal cuando hay
  truncado. La cancelación conserva la salida parcial.
- `src/coding/session.[ch]`: nuevo `tau_bash_execution`, parseo/serialización
  de entradas `type:"message"` con `message.role:"bashExecution"`, copia/free,
  `tau_session_append_bash_execution()` y proyección a mensajes `user` para el
  contexto. `tau_session_active_messages_json()` devuelve el array crudo usado
  por `get_messages`, incluidas las entradas excluidas.
- `src/cli/rpc.c`: `bash` emite `bash_execution_update` con `id` y `delta`,
  registra la entrada en la sesión y responde con el resultado final. El hilo
  lector detecta `abort_bash` y activa un flag mutex que consulta el runner;
  `get_messages` usa el array crudo. No se emite `bash_execution_end` porque
  `pi` tampoco lo hace: la respuesta `bash` es el evento final.
- `test/test_bash_exec.c`: streaming, cancelación y salida parcial.
- `test/test_session.c`: persistencia, recarga, proyección y JSON crudo de
  `bashExecution`, incluido `excludeFromContext`.
- `test/cli_rpc.sh`: eventos de streaming, `get_messages` con entradas crudas y
  `excludeFromContext`.
- `test/rpc_bash_abort.py`: abort real de un `sleep` largo, salida parcial,
  ausencia de `exitCode` y registro `cancelled:true`.
- `test/rpc_bash_context.py`: servidor OpenAI local que comprueba que el texto
  incluido llega al provider y el excluido no.
- `test/rpc_client.py`: la espera de la respuesta `bash` filtra
  `type:"response"` para no confundirla con `bash_execution_update`.

## Semántica

- `get_messages` devuelve los mensajes almacenados, no la proyección del
  contexto. Una entrada con `excludeFromContext:true` sigue apareciendo ahí.
- El contexto del modelo omite las entradas excluidas y convierte las demás al
  texto de `pi`: `Ran \`cmd\``, bloque de salida o `(no output)`, código de
  salida distinto de cero, cancelación y ruta del archivo completo.
- `abort_bash` mata el grupo de procesos y responde con `cancelled:true` y sin
  `exitCode`; la entrada de sesión refleja lo mismo.
- `bash_execution_update` usa la salida sanitizada, no los bytes ANSI crudos.

## Verificación

- Cinco matrices locales en 66/66: Debug GCC, Release GCC, Debug Clang,
  GCC ASan/UBSan+LSan y Clang ASan/UBSan+LSan.
- `test_bash_exec` pasa 53 checks; `test_session` pasa 520 checks.
- `cli_rpc`, `cli_rpc_python`, `cli_rpc_concurrency`, `cli_rpc_bash_abort` y
  `cli_rpc_bash_context` pasan también bajo sanitizers.
- Todas las pruebas usan sólo `127.0.0.1`; no hay red externa.
- CI macOS se valida con el commit de este resumen.

## Límites

- `get_state.messageCount` sigue contando mensajes proyectados, así que una
  entrada `bashExecution` excluida no incrementa el conteo. `pi` usa el array
  crudo; es una divergencia menor pendiente.
- La cancelación usa `SIGKILL` directo al grupo, sin intento previo de
  `SIGTERM`.
- `export_html` todavía no renderiza `bashExecution`; eso corresponde a la fase
  3 de paridad HTML.

## Próximos pasos

1. Paridad opcional de HTML: template/JS, temas, Markdown, metadatos y
   renderers de tools, incluido `bashExecution`.
2. Ampliar la API C con steering/follow-up y acceso tipado a mensajes.
3. Cerrar M5 y retomar M6 (TUI).
