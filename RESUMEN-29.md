# Resumen 29 - API C embebida

Fecha: 2026-10-26

## Objetivo

Cerrar el entregable de API C estable de M5: headers públicos en `include/tau/`,
tipos opacos, ownership explícito, instalación/export y un consumidor de prueba
que no incluya headers internos.

## Implementación

- `include/tau/client.h`: `tau_client` opaco, `tau_status`, `tau_error`
  (propiedad del caller), `tau_client_config`, `tau_client_event` y
  `tau_client_event_cb`.
- `include/tau/tau.h`: umbrella público y macros `TAU_VERSION_*`.
- `tau_client_config` acepta `model`, `api_key`, `base_url`, `cwd`,
  `system_prompt`, `session_path`, allow/deny de tools, `no_tools`,
  `thinking_level`, límites de tokens/tiempo/reintentos, `faux_text` y callback
  de eventos.
- `tau_client_new` resuelve `provider/id[:thinking]`, catálogo, auth (clave
  explícita, `auth.json` o env), base URL y provider. Para `faux/faux` crea el
  provider determinista.
- Crea las siete tools con el cwd resuelto, aplica el filtro de tools y compone
  el system prompt por defecto (o usa el provisto).
- Abre una sesión existente con `tau_session_open` o crea una nueva (en memoria
  si no hay `session_path`). Carga los mensajes de la rama activa en el agente.
- `tau_client_prompt` ejecuta el agente, persiste cada `message_end` en la
  sesión, serializa los eventos como JSON y guarda el texto final del assistant.
- `tau_client_abort` es cooperativo y seguro desde el callback de eventos.
- Accessors: `tau_client_last_text`, `tau_client_message_count`,
  `tau_client_session_id`, `tau_client_session_path`.
- CMake agrega `src/api/client.c`, `include/` como include público, instalación
  de librerías/headers y `tauConfig.cmake`/`tauTargets.cmake` con
  `find_dependency(CURL)`.

## Tests

- `test_embedded`: 32 checks, compilado sólo con `<tau/tau.h>`.
  - Sesión en memoria: texto vacío inicial, prompt, texto final, conteo de
    mensajes, id, ausencia de path y eventos `agent_start`/`agent_end`/
    `message_end` con JSON válido.
  - Segundo prompt sobre la misma sesión en memoria.
  - Sesión en archivo: creación, path reportado, persistencia, reapertura,
    carga del historial y continuación.
  - Errores: `model` ausente, provider desconocido, `tau_client_prompt(NULL,...)`
    y `tau_client_free(NULL)`.
- Matriz completa: 61 tests CTest en Debug GCC, Release GCC, Debug Clang, GCC
  ASan/UBSan+LSan y Clang ASan/UBSan+LSan.
- Instalación: `cmake --install build --prefix /tmp/opencode/tau-install`;
  consumidor externo con `find_package(tau CONFIG REQUIRED)` y
  `target_link_libraries(app PRIVATE tau::tau_core)` compiló y ejecutó un prompt
  faux.

## Divergencias y límites

- Un prompt a la vez. No hay steering/follow-up, abort concurrente ni acceso
  tipado a mensajes; los eventos se entregan como JSON.
- No hay providers personalizados en el ABI público; se usan los del catálogo,
  los fallbacks Anthropic/OpenAI y `faux`.
- `model` es obligatorio; no hay modelo por defecto.
- Una sesión existente debe tener el mismo cwd que el cliente.
- No se cargan settings, trust, `AGENTS.md`/`CLAUDE.md`, skills ni prompt
  templates; el consumidor puede pasar `system_prompt`, `tools` y `cwd`.
- Se persisten mensajes y usage, pero no entradas `model_change` ni
  `thinking_level_change`.
- `stop_reason` `error`, `aborted` y `pending` devuelven error; `length` se
  acepta como respuesta truncada válida.
- El paquete instalado incluye `libtau_yyjson.a` y `libtau_utf8proc.a` como
  dependencias estáticas de `tau_core`.

## Pendientes relacionados

1. Steering/follow-up y acceso tipado a mensajes en la API C.
2. Providers personalizados y hooks de tools.
3. Carga opcional y trust-aware de recursos de proyecto.
4. Verificación de instalación/consumidor en macOS.
