# Resumen 34 - Política de backpressure RPC

Fecha: 2026-10-27

## Objetivo

Cerrar el pendiente de backpressure de stdin/stdout con una política explícita y
una prueba de carga que demuestre que no se pierden respuestas cuando el pipe de
salida se llena.

## Política

- **stdin**: el loop lee un comando JSONL por vez con `getline()`. Si el
  productor escribe más rápido de lo que el agente consume, el pipe se llena y
  el productor queda bloqueado. No hay una cola propia ni un hilo lector.
- **stdout**: cada respuesta/evento se serializa y se escribe con
  `fwrite()` + `fputc('\n')` + `fflush()`. Si el consumidor no lee, el pipe se
  llena y `tau` queda bloqueado en la escritura. No hay buffering ilimitado en
  espacio de usuario ni descarte de eventos.
- Un error de escritura o `fflush()` se convierte en `TAU_ERR_IO` y termina el
  loop. `SIGPIPE` se ignora para que un stdout cerrado produzca un error
  controlado en lugar de matar el proceso.
- El modelo sigue siendo de un solo hilo: no hay un hilo escritor ni un reactor
  separado. El backpressure es el bloqueo natural del pipe.

## Cambios

- `test/rpc_client.py`: nueva sonda `check_backpressure()`. Escribe 300
  comandos `get_state` sin leer la salida, cierra stdin, espera 200 ms para que
  el pipe de stdout se llene y recién entonces lee todo. Verifica que lleguen
  exactamente 300 respuestas, que el proceso termine con estado 0 y que no haya
  stderr.
- La prueba existente de stdout cerrado sigue verificando el camino de EPIPE.

## Verificación

- `python3 test/rpc_client.py build/tau` pasa.
- `cli_rpc_python` pasa en `build`, `build-release`, `build-clang`, `build-san`
  y `build-clang-san`.
- Los 63 tests siguen pasando en la matriz local de cinco builds.
- La verificación macOS se cubre con el mismo test en CI.

## Límites

- No se puede observar el estado "en vuelo" desde RPC porque el loop es
  síncrono; el backpressure se prueba como bloqueo y posterior drenaje, no con
  comandos concurrentes.
- La prueba usa un umbral de 300 respuestas, suficiente para superar el buffer
  típico de 64 KiB. No depende de un tamaño de buffer específico del sistema.
- La concurrencia real durante un prompt (`steer`/`follow_up`/`abort`) sigue
  pendiente.

## Próximos pasos

1. Concurrencia real de `steer`/`follow_up`/`abort` durante un prompt.
2. Paridad opcional de `bashExecution`/`bash_execution_update`/abort real.
3. Paridad opcional de HTML (template, temas, Markdown, renderers).
