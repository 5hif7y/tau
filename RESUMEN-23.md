# Resumen 23 - Primera rebanada de RPC JSONL

Fecha: 2026-10-25

## Objetivo

Iniciar M5 implementando `--mode rpc` sobre el mismo agent loop, sesiones,
tools, settings y compactación que ya usan `--print` y `--mode json`. El modo
RPC lee un comando JSON por línea desde stdin y escribe respuestas y eventos
JSONL por stdout.

## Implementación

- `src/cli/rpc.[ch]`:
  - Bucle síncrono con `getline`, parseo estricto de un objeto JSON por línea,
    correlación por `id`, respuestas `{"type":"response","command":...,
    "success":true|false}` y errores con `error`.
  - `prompt` ejecuta el agente, emite sus eventos, persiste los `message_end`
    en la sesión y finalmente responde con `disposition:"started"`.
  - Comandos de lectura: `get_state`, `get_messages`,
    `get_last_assistant_text`, `get_session_stats`, `get_entries` (con `since`),
    `get_tree`, `get_commands`, `get_available_models` y
    `get_available_thinking_levels`.
  - Comandos de mutación: `set_thinking_level`, `cycle_thinking_level`,
    `set_steering_mode`, `set_follow_up_mode`, `set_auto_compaction`,
    `set_auto_retry` y `clear_queue`.
  - Compactación: `compact` con `customInstructions`; emite
    `compaction_start`/`compaction_end` con `reason:"manual"` y devuelve el
    resultado JSON de `tau_compaction_run`.
  - La compactación automática previa al prompt emite
    `compaction_start`/`compaction_end` con `reason:"threshold"`.
  - Eventos adicionales: `agent_settled` y `thinking_level_changed`.
  - `abort`, `abort_retry` y `abort_bash` son no-ops exitosos en este bucle
    síncrono. `steer`/`follow_up` en idle devuelven un error explícito.
  - Los comandos todavía no implementados (`set_model`, `cycle_model`,
    `new_session`, `switch_session`, `fork`, `clone`, `bash`, `export_html`,
    `set_session_name`, `get_fork_messages`) devuelven
    `"Command is not implemented yet"`.
  - `extension_ui_response` se ignora; EOF cierra el bucle con código 0.
- `src/cli/main.c`:
  - `cmd_agent` acepta un flag `rpc`, no exige prompt y no ejecuta la
    compactación automática de arranque (RPC la hace antes de cada prompt).
  - `--mode rpc` se enruta a `cmd_agent`; `--compact` combinado con RPC se
    rechaza.
  - El runtime RPC reutiliza proveedor, auth, tools, skills, prompt templates,
    system prompt, settings y sesión ya inicializados.
- `src/coding/session.[ch]`: `tau_session_entry_json` copia el objeto JSONL
  almacenado de una entrada, usado por `get_entries` y `get_tree`.
- `src/ai/model.[ch]`: `tau_ai_thinking_level_count` y
  `tau_ai_thinking_level_at` exponen el orden `off`, `minimal`, `low`,
  `medium`, `high`, `xhigh`, `max` para `get_available_thinking_levels` y
  `cycle_thinking_level`.
- `CMakeLists.txt` y `test/CMakeLists.txt`: `rpc.c` se compila en `tau`; el
  antiguo `cli_json_rpc` con `WILL_FAIL` se reemplaza por el test real
  `cli_rpc`.

## Pruebas

- `test/cli_rpc.sh` cubre:
  - `get_state`, `get_available_thinking_levels`, `get_available_models`,
    `get_commands`, `get_messages`, `get_last_assistant_text`,
    `get_session_stats`, `get_entries` (incluido `since`) y `get_tree`.
  - Eventos de agente, `agent_settled`, respuesta de `prompt` y persistencia
    del header/mensajes en la sesión.
  - Errores de parseo y comandos desconocidos.
  - Compactación manual con instrucciones, resultado, entrada `compaction` y
    segundo intento fallido.
  - Compactación automática con eventos `threshold`.
  - Thinking levels con un modelo de razonamiento, persistencia de
    `thinking_level_change` y ciclo `high` -> `xhigh`.
  - Descubrimiento y expansión de prompt templates y skills.
  - Modos de cola, `clear_queue`, `set_auto_compaction` y rechazo de
    `steer`/`follow_up`.
  - EOF sin comandos y rechazo de `--compact` con `--mode rpc`.
- `test_model`: 62 checks, incluidos `tau_ai_thinking_level_count`/`_at`.
- `test_session`: 437 checks, incluido `tau_session_entry_json` válido e
  índice inválido.
- `58` tests CTest (39 unitarios + 19 CLI), verdes en Debug GCC, Release GCC,
  Debug Clang, GCC ASan/UBSan+LSan y Clang ASan/UBSan+LSan.

## Divergencias

- El bucle RPC es síncrono. No hay concurrencia real para `steer`,
  `follow_up` ni `abort` durante un prompt; la respuesta de `prompt` se envía
  después de completar el agente.
- `get_state` reporta siempre `isStreaming:false`, `isCompacting:false` y
  `pendingMessageCount:0`.
- `get_available_models` incluye el modelo actual, todo el catálogo embebido y
  `faux`; los costos se serializan en cero y no se filtra por proveedores
  configurados.
- `get_commands` usa `scope:"project"` y `origin:"top-level"` para todos los
  recursos.
- `set_auto_retry` sólo guarda el flag; el loop no configura retries.
- La compactación automática en `--mode json` sigue sin emitir eventos; RPC sí
  los emite.
- La API C estable (`include/tau/`) todavía no existe.

## Siguiente

1. Implementar `set_model`/`cycle_model` resolviendo proveedor y auth en
   caliente, y los comandos de sesión (`new_session`, `switch_session`, `fork`,
   `clone`).
2. Evaluar concurrencia real para steering/abort durante prompts, o documentar
   formalmente el límite si el cliente de `pi` no lo requiere.
3. Extraer una API C estable en `include/tau/` y un cliente de prueba.
4. Añadir backpressure explícito de stdout y cierre ordenado por señales.
