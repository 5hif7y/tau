# RESUMEN-45 - Tools asíncronas y DeepSeek

Fecha: 2026-10-31

## DeepSeek

Se añadió DeepSeek al catálogo embebido reutilizando el adaptador
`openai-completions`:

| Modelo | Contexto | Salida máxima | Visión |
|---|---:|---:|---|
| `deepseek-flash` | 1.000.000 | 384.000 | sí |
| `deepseek-v4-pro` | 1.000.000 | 384.000 | no |

- Base URL: `https://api.deepseek.com`.
- Auth: `DEEPSEEK_API_KEY` (ya estaba en `src/ai/auth.c`).
- `deepseek` también funciona como proveedor de respaldo para IDs no listados,
  usando la misma base URL y API OpenAI-compatible.
- `test_model` verifica API, base URL, contexto, límite de salida, thinking,
  tools e imágenes.

## Tools asíncronas

`tau_agent_tool` conserva `execute` para callbacks síncronos y añade:

```c
typedef struct tau_agent_tool_job tau_agent_tool_job;

typedef int (*tau_agent_tool_start_fn)(
    tau_agent *agent, const tau_agent_tool_call *call,
    tau_agent_tool_result *result, tau_agent_tool_job *job,
    void *userdata, tau_err *err);

typedef void (*tau_agent_tool_cancel_fn)(
    tau_agent_tool_job *job, void *userdata);

int tau_agent_tool_job_complete(tau_agent_tool_job *job);
bool tau_agent_tool_job_aborted(tau_agent_tool_job *job);
```

Comportamiento:

- `start` puede completar el resultado y llamar a
  `tau_agent_tool_job_complete` antes de volver, o retener `job` y completarlo
  desde otro hilo.
- Si `start` devuelve `TAU_OK`, el agente espera el job. Si devuelve error, el
  tool falla inmediatamente y `job` deja de ser válido.
- En modo paralelo el agente arranca todos los jobs asíncronos, ejecuta los
  tools síncronos mientras avanzan y espera los jobs en orden de llamada. Los
  resultados se agregan en el orden original de los tool calls.
- `tau_agent_abort` marca los jobs como abortados. El worker puede consultar
  `tau_agent_tool_job_aborted`; el callback opcional `cancel` se invoca una vez
  desde el hilo del agente.
- El worker sólo debe escribir el `tau_agent_tool_result` y llamar a
  `tau_agent_tool_job_complete`. No debe invocar `tau_agent_tool_update` ni
  otros hooks del agente desde otro hilo.
- Los callbacks síncronos (`execute`) siguen serializados para conservar el
  orden de eventos de `pi`.
- El agente bloquea mientras espera el job, así que el worker debe correr en
  otro hilo/tarea. En embedded single-thread sin event loop separado se usa
  `execute`.

Implementación:

- `src/agent/tool_job.[ch]`: job opaco con mutex/cond, espera temporizada y
  estado de aborto.
- `src/platform/thread.[ch]`: `tau_cond_timedwait`.
- `src/agent/loop.c`: arranque de jobs, ejecución de tools síncronos, espera y
  eventos `tool_execution_start/end`.
- `test_agent`: test de `start` que completa de forma síncrona y test de dos
  jobs concurrentes con barrera y timeout.

## Verificación

- `ctest --test-dir build`: 75/75.
- `ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-clang-san`: 75/75.
- `test_agent`: 423 checks.
- CI Linux gcc/clang Debug/Release, Linux clang ASan/UBSan y macOS clang.

## Siguiente

Para M8 se propone Lua 5.4 embebido + ABI C versionada, con Lua opcional en el
build. LuaJIT se descarta por defecto por portabilidad y cross-compile. Sin
TypeScript, JavaScript ni QuickJS. La decisión queda pendiente de confirmación
antes de empezar el host.
