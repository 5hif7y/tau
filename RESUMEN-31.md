# Resumen 31 - Cliente RPC externo en Python

Fecha: 2026-10-26

## Objetivo

Agregar una prueba de interoperabilidad que hable el protocolo RPC JSONL de
`tau` desde un proceso externo, sin usar los helpers internos de C ni el shell
test. La revisión fijada de `pi` no incluye un cliente Python, así que el
cliente es propio y verifica el contrato observable del servidor.

## Cambios

- `test/rpc_client.py`: cliente Python 3 sólo con biblioteca estándar. Crea un
  `HOME`, `TAU_CODING_AGENT_DIR` y proyecto temporales, lanza
  `tau --mode rpc --no-session --model faux/faux --faux-text "python client"` y
  habla JSONL por stdin/stdout.
- El cliente comprueba:
  - `get_state` responde con éxito.
  - La respuesta de `prompt` tiene `disposition:"started"` y aparece antes de
    `agent_start` y de `agent_settled`.
  - `agent_settled` informa `aborted:false`.
  - `get_messages` devuelve `user` y `assistant`.
  - `get_last_assistant_text` devuelve el texto del proveedor faux.
  - `bash` ejecuta `printf 'py'` y devuelve `output:"py"`.
  - Al cerrar stdin, el proceso termina con estado 0.
  - Con stdout cerrado, el proceso no reporta éxito: sale con error de I/O
    (`stdout` en stderr) en lugar de terminar por `SIGPIPE`.
- El lector de stdout usa un hilo y una `queue.Queue`. `select` sobre el stream
  de texto de Python no es suficiente porque `readline()` puede dejar líneas ya
  leídas en el buffer de usuarios mientras el fd aparece sin datos.
- `test/CMakeLists.txt`: `find_package(Python3 COMPONENTS Interpreter QUIET)` y,
  si está disponible, registra `cli_rpc_python` con el ejecutable `tau` como
  argumento. Sin Python 3 el test no se registra y el resto de la suite no
  cambia.
- No hay cambios en el runtime de `tau`; Python es una dependencia opcional sólo
  de test.

## Verificación

- `python3 test/rpc_client.py "$PWD/build/tau"` imprime `rpc_client: ok`.
- El cliente también cierra el stdout del proceso hijo y verifica que `tau` sale
  con error de I/O en vez de morir por `SIGPIPE`.
- `ctest --test-dir build -R cli_rpc_python --output-on-failure` pasa.
- La matriz completa pasa con 63 tests cuando Python 3 está disponible:
  Debug GCC, Release GCC, Debug Clang, GCC ASan/UBSan+LSan y Clang
  ASan/UBSan+LSan.
- El test usa sólo procesos locales y el proveedor faux; no contacta redes.

## Límites

- No es el cliente RPC TypeScript de `pi`; no se probó ese cliente contra `tau`.
- Cubre un subconjunto del protocolo (estado, prompt, mensajes, último texto y
  `bash`), no todos los comandos ni la concurrencia.
- Sigue vigente el límite del bucle síncrono: `steer`, `follow_up` y `abort`
  durante un prompt no se procesan hasta que el run termina.

## Próximos pasos

1. Concurrencia real y backpressure RPC.
2. Verificación en macOS.
3. Paridad opcional de `bashExecution`/HTML.
