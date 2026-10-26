# Resumen 27 - RPC `bash`

Fecha: 2026-10-26

## Objetivo

Implementar el comando RPC `bash` con ejecución en el cwd de la sesión,
resultado compatible con `pi` y cobertura determinista.

## Implementación

- Nuevo módulo `src/coding/bash_exec.[ch]` con `tau_bash_execute`.
- Ejecuta `/bin/bash -c` mediante `tau_proc_run`, capturando stdout y stderr
  combinados. No aplica timeout, igual que el `bash` local de `pi`.
- Valida que el cwd exista antes de lanzar el proceso.
- Sanitiza la salida: elimina secuencias ANSI CSI/OSC, normaliza `\r`,
  descarta bytes de control, reemplaza UTF-8 inválido y elimina U+FFF9..U+FFFB.
- Trunca por cola a las últimas 2000 líneas o 50 KiB, respetando límites de
  UTF-8. Si hay truncado, escribe la salida completa sanitizada en
  `<tmp>/tau-XXXXXX/output.log` con modo `0600` y devuelve `fullOutputPath`.
- `rpc_bash` devuelve `output`, `exitCode`, `cancelled` (siempre `false` por
  ahora), `truncated` y `fullOutputPath` cuando existe.
- Acepta `excludeFromContext` por compatibilidad de wire, pero todavía no
  registra el resultado en la sesión ni en el contexto del modelo.
- `abort_bash` sigue siendo un no-op; no se emiten eventos
  `bash_execution_update`.

## Tests

- `test_bash_exec`: 44 checks. Cubre salida básica, exit code no cero,
  sanitización ANSI/CR/control/UTF-8 inválido, truncado por líneas y bytes,
  archivo de salida completa, comando vacío y cwd inválido.
- `cli_rpc`: agrega éxito, exit code, cwd, sanitización, comando vacío,
  comando faltante, `excludeFromContext`, truncado y `fullOutputPath`.
- Matriz completa: 60 tests CTest pasan en Debug GCC, Release GCC, Debug Clang,
  GCC ASan/UBSan+LSan y Clang ASan/UBSan+LSan.

## Divergencias

- El resultado no se agrega como mensaje `bashExecution` a la sesión ni al
  contexto del LLM; `get_messages` no lo incluye y `excludeFromContext` no
  tiene efecto.
- No hay streaming de salida ni `bash_execution_update`.
- `tau_proc_run` bufferiza toda la salida en memoria antes de truncar; `pi`
  mantiene un buffer rodante y escribe el archivo completo durante la
  ejecución.
- El nombre/ruta del archivo temporal difiere de `pi` (`output.log` dentro de
  un directorio `tau-XXXXXX`).
- La ejecución es síncrona: el bucle RPC no atiende `abort_bash` ni otros
  comandos mientras el comando corre.

## Pendientes relacionados

1. Registrar `bashExecution` en la sesión y proyectarlo al contexto como `pi`.
2. Emitir `bash_execution_update` y soportar cancelación real.
3. Limitar la memoria con buffer rodante durante la ejecución.
