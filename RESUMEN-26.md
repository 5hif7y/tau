# Resumen 26 - Estado del proyecto y pausa

Fecha: 2026-10-26

## Objetivo

Cerrar la sesión de trabajo con el estado del port documentado, la verificación
completa y una lista explícita de pendientes, sin iniciar una nueva rebanada de
implementación.

## Estado actual

- `HEAD`: `cf2c608 feat: add RPC session switching`, publicado en
  `origin/main`.
- M0-M4 completos. M5 (RPC y API C) en progreso.
- RPC implementa el bucle JSONL síncrono, prompts/eventos, inspección de
  sesión, estadísticas, compactación manual/automática, model switching,
  thinking levels, modos de cola, descubrimiento de comandos y comandos de
  sesión (`new_session`, `switch_session`, `fork`, `clone`,
  `get_fork_messages`, `set_session_name`).
- Las sesiones guardan nombres de display como entradas `session_info`,
  soportan `parentSession`, ramas en memoria y persistencia JSONL v3 con
  migración v1/v2.
- La API C estable (`include/tau/`) todavía no existe; `src/cli/rpc.h` es una
  interfaz interna de la CLI.

## Verificación

- `58` tests CTest (`39` unitarios + `19` CLI) pasan en:
  - Debug GCC.
  - Release GCC.
  - Debug Clang.
  - GCC con ASan/UBSan+LSan.
  - Clang con ASan/UBSan+LSan.
- `test_session`: `488` checks.
- `test_coding_tools`: `248` checks.
- `test_agent`: `389` checks.
- `test_model`: `62` checks.
- `test_compaction`: `95` checks.
- `cli_rpc`: cubre el bucle RPC, eventos, compactación, model switching,
  thinking levels, creación/cambio/fork/clone de sesión, nombres y
  `parentSession`, descubrimiento de comandos, errores y cierre por EOF.
- Los tests usan sólo servidores locales `127.0.0.1`; no hay red externa.

## Pendientes

Orden propuesto para retomar:

1. **RPC `bash`**: ejecutar el comando en el cwd de la sesión y devolver
   `output`, `exitCode`, `cancelled`, `truncated` y `fullOutputPath`. Falta
   decidir si se agrega el rol/mensaje `bashExecution` y sus campos de sesión,
   o si se documenta una divergencia sin registrar el resultado en contexto.
   También quedan los eventos `bash_execution_update` y el abort real.
2. **RPC `export_html`**: exportar la sesión a HTML. La paridad completa de
   `pi` incluye temas, assets, renderers de tools y markdown; una primera
   rebanada puede cubrir un export básico y documentar lo faltante.
3. **API C estable (`include/tau/`)**: headers públicos, tipos opacos,
   ownership documentado, reglas de instalación/export y un test de consumidor
   embebido. `rpc.h` no debe convertirse en ABI público.
4. **Concurrencia y backpressure RPC**: procesar `steer`, `follow_up`, `abort`
   y `abort_bash` mientras un prompt está en curso; responder `prompt` al
   inicio; agregar backpressure explícito de stdin/stdout y cierre ordenado por
   señales.
5. **Cliente de prueba en Python** (el provisto por `pi`) apuntando a `tau`.
6. **Verificación macOS**: compilar y correr la suite con Clang en macOS.
7. **TUI (M6)**: diferida hasta cerrar M5 y validar paridad non-interactive.

## Divergencias vigentes

- El bucle RPC es síncrono; no hay concurrencia real durante un prompt.
- La respuesta de `prompt` se envía después de completar el agente.
- `bash` y `export_html` todavía devuelven "Command is not implemented yet".
- `switch_session` rechaza sesiones con un cwd guardado distinto del cwd del
  proceso porque el runtime C no rebindea tools ni system prompt.
- Los reemplazos de sesión conservan el modelo y thinking level actuales; no
  restauran el último `model_change`/`thinking_level_change` de la rama.
- No se emiten `session_start`/`session_shutdown` en RPC para
  `new_session`/`switch_session`/`fork`/`clone`; `set_session_name` sí emite
  `session_info_changed`.
- `get_available_models` serializa costos en cero y no soporta scopes de
  modelos (`isScoped` siempre es `false`).
- `get_commands` usa `scope:"project"` y `origin:"top-level"` para todos los
  recursos.
- `set_auto_retry` sólo guarda el flag; el loop no configura retries.
- `get_state` reporta `isStreaming:false`, `isCompacting:false` y
  `pendingMessageCount:0` por el diseño síncrono.

## Pausa

No hay cambios de código en vuelo. Al reanudar, elegir el primer pendiente de
la lista, implementarlo con tests, correr la matriz completa de cinco builds,
actualizar `README.md`, `PLAN-1.md`, `docs/PORT-PLAN.md` y este archivo (o el
siguiente `RESUMEN-*`), y commitear rutas explícitas.
