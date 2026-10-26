# Resumen 30 - RPC prompt preflight y cierre por señales

Fecha: 2026-10-26

## Objetivo

Alinear la respuesta del comando `prompt` con `pi` y permitir que el bucle RPC
termine de forma ordenada ante señales, sin dejar de documentar que la
concurrencia real sigue pendiente.

## Cambios

- `rpc_prompt` ejecuta el preflight (expansión de skill/prompt template,
  compactación, creación del agente y carga del historial) y recién entonces
  envía `{"id":...,"type":"response","command":"prompt","success":true,
  "data":{"disposition":"started"}}`.
- La respuesta se emite antes de `agent_start` y de `tau_agent_prompt`, como en
  `pi`. Los errores de preflight siguen devolviendo una respuesta de error.
- Después del run se emite `agent_settled` con `aborted`; también se emite si el
  run falla después de aceptar el prompt. En ese caso no se envía una segunda
  respuesta de error: los eventos del agente llevan el fallo y el loop sigue
  atendiendo comandos.
- `write_line` ahora verifica `fflush(stdout)`, no sólo `fwrite`/`fputc`, para
  detectar un stdout cerrado o con errores de escritura.
- `src/platform/signal.h` y `src/platform/posix/signal.c` aíslan `sigaction`:
  instalan SIGINT/SIGTERM/SIGHUP, ignoran SIGPIPE y restauran las acciones
  previas. `tau_rpc_loop` sólo aporta el handler y el flag.
- `tau_rpc_loop` instala el guard al entrar y lo restaura al salir. El handler
  sólo escribe un flag `volatile sig_atomic_t`; el loop lo consulta antes de
  leer y después de cada comando.
- `getline` maneja `EINTR`: si no hay señal de cierre, limpia el error y
  reintenta; si el flag está activo, termina con `TAU_OK`.
- `SIGPIPE` se ignora durante el loop para que un stdout cerrado se convierta en
  `TAU_ERR_IO` en lugar de terminar el proceso. Los handlers originales se
  restauran al salir.
- `ferror(stdin)` sólo se reporta como error si no hubo una señal de cierre.

## Tests

- `cli_rpc` ahora verifica el orden `prompt response` < `agent_start` <
  `agent_settled` mediante `expect_order`.
- `cli_rpc` inicia un RPC en un FIFO, espera una respuesta `get_state`, envía
  `SIGTERM` y comprueba que el proceso sale con estado 0.
- `test_signal` cubre 11 checks: instalación de handlers para SIGINT/SIGTERM/
  SIGHUP, ignorar SIGPIPE y restauración.
- `test_embedded` sigue pasando (32 checks).
- La suite completa (62 tests) se corre en los cinco builds de la matriz.

## Límites

- El bucle sigue siendo síncrono: no procesa `steer`, `follow_up` ni `abort`
  mientras `tau_agent_prompt` está bloqueado. Esos comandos se atienden después
  de que el run termina.
- La señal durante un prompt no aborta el agente de inmediato; el flag se
  atiende cuando el run vuelve al loop.
- El backpressure es bloqueante (`fwrite` + `fflush`); no hay cola no bloqueante
  ni política explícita de límites para stdin/stdout.
- No se encontró un cliente RPC en Python en la revisión fijada de `pi`; el
  cliente de interoperabilidad externo queda como pendiente separado. Se agregó
  un cliente Python propio en `RESUMEN-31.md`.

## Próximos pasos

1. Concurrencia real y backpressure RPC.
2. Cliente externo de interoperabilidad.
3. Verificación en macOS.
4. Paridad opcional de `bashExecution`/HTML.
