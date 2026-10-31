# RESUMEN-44 - Writer de stdout no bloqueante con cola

Fecha: 2026-10-30
Estado: implementado y verificado en las cinco matrices locales y en CI
(75/75, commit `d9b197d`).

## Objetivo

Cerrar el follow-up de stdout: un consumidor lento o que deja de leer el pipe
no debe detener al agente. La salida de CLI (`--print`/`--mode json`) y de RPC
se encola y la drena un hilo dedicado.

## 1. Writer con cola

`src/platform/stdout_writer.[ch]` define `tau_stdout_writer`:

- `tau_stdout_writer_new()` crea la cola mutex/cond y arranca el hilo escritor.
- `tau_stdout_writer_write()` copia el bloque a memoria y lo encola. El
  productor nunca hace `fwrite` ni espera al pipe.
- `tau_stdout_writer_close()` marca cierre, drena lo pendiente, hace `join` del
  hilo y libera el writer. Devuelve el error asíncrono si el hilo falló.
- `tau_stdout_writer_set_failure_cb()` permite al consumidor despertar su bucle
  cuando el writer detecta un error.

La cola está acotada a 16 MiB. Si se llena, `write` devuelve `TAU_ERR_AGAIN` en
vez de bloquear al agente. Un fallo de `fwrite`/`fflush` se guarda como
`TAU_ERR_IO`; las escrituras posteriores también fallan.

## 2. Integración CLI

`src/cli/main.c` crea el writer antes de compactar o ejecutar el prompt y lo
comparte con los callbacks de eventos JSON/texto y con los eventos de
compactación. Al salir, `close` vacía la cola antes de terminar el proceso. Si
el cierre falla, la CLI sale con error en vez de perder salida en silencio.

## 3. Integración RPC

`src/cli/rpc.c` encola cada respuesta y evento en el writer en lugar de escribir
directamente. El callback de fallo llama a `rpc_input_set_error()`, que despierta
al lector y hace que el bucle principal salga con `TAU_ERR_IO`. Esto conserva el
comportamiento probado de `cli_rpc_python`: si el cliente cierra stdout, `tau`
termina con error en lugar de quedarse esperando stdin.

El puntero `rpc_active_state` es el único estado global nuevo del RPC. Se fija y
se limpia en `tau_rpc_loop()` desde el hilo principal; sólo se usa para que
`write_line()` localice el writer activo.

## 4. Pruebas

- `test/test_stdout_writer.c` (13 checks): crea un writer, redirige stdout a un
  archivo temporal, verifica orden/contenido, comprueba el drenaje al cerrar y
  valida argumentos nulos.
- `cli_rpc_python` sigue verificando 300 respuestas con el pipe sin drenar y el
  cierre de stdout con salida I/O.
- Suite completa: 75/75 en Debug GCC, Release GCC, Debug Clang, GCC
  ASan/UBSan+LSan y Clang ASan/UBSan+LSan.
- CI verde en los seis jobs (Linux gcc/clang Debug y Release, Linux clang
  ASan/UBSan y macOS clang) para `d9b197d`.

## Límites y divergencias

- La cola es acotada: 16 MiB. Un productor que supere ese límite recibe
  `TAU_ERR_AGAIN`; no se descarta salida silenciosamente.
- `close` puede esperar si el consumidor nunca drena el pipe; el objetivo es no
  bloquear al agente durante la ejecución, no evitar el bloqueo al terminar.
- Los callbacks C de tools siguen siendo síncronos y no se solapan.
- Las extensiones TypeScript y la TUI siguen fuera del alcance actual.

## Siguiente

1. API asíncrona de tools para overlap real.
2. `extension_ui_*`/extensiones TypeScript si entran en alcance.
3. Retomar M6 (TUI).

La lista transparente y actualizada vive en `TODO.md`.
