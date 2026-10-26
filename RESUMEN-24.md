# Resumen 24 - Model switching en RPC

Fecha: 2026-10-26

## Objetivo

Completar los comandos `set_model` y `cycle_model` de M5 sobre el mismo runtime
RPC, resolviendo proveedor y credenciales en caliente, persistiendo el cambio en
la sesión y ajustando el thinking level al modelo destino.

## Implementación

- `src/cli/rpc.h`:
  - `tau_rpc_runtime` ahora conserva punteros al `tau_ai_auth`, al proveedor
    `faux`, a su flag de inicialización y al texto de `--faux-text`, además de
    `api_key_opt` y `base_url_override`.
  - `provider`, `base_url`, `api_key`, `spec`, `model_info` y `use_faux` siguen
    siendo mutables durante el loop.
- `src/cli/main.c`:
  - Pasa `&auth`, `api_key_opt`, el `--base-url` original, `&faux`,
    `&faux_ready` y `faux_text` al runtime RPC.
  - El `base_url` derivado del catálogo ya no se confunde con el override
    explícito de la CLI.
- `src/cli/rpc.c`:
  - Lista de modelos disponible unificada para `get_available_models`,
    `set_model` y `cycle_model`: catálogo en orden estable, modelo actual si no
    pertenece al catálogo, y `faux` al final.
  - Los modelos del catálogo se incluyen sólo si su proveedor tiene credenciales
    resolubles (`--api-key`, auth file o variable de entorno) o si son el modelo
    actual.
  - `set_model` valida `provider`/`modelId`, distingue "Model not found" de
    "No API key", resuelve auth, elige API y base URL, y devuelve el objeto
    `Model` en `data`.
  - `cycle_model` avanza al siguiente modelo en el orden estable y devuelve
    `{model, thinkingLevel, isScoped:false}`, o `null` si sólo hay un modelo.
  - Cada cambio agrega `model_change` a la sesión y hace flush.
  - El thinking level se hereda del modelo anterior o del default global; se
    fuerza `off` en modelos sin razonamiento. Si cambia, se agrega
    `thinking_level_change` y se emite `thinking_level_changed`.
  - Cambiar a `faux` inicializa el proveedor normal (no el de compactación) con
    `--faux-text` o `"faux response"`.
- `test/cli_rpc.sh`:
  - Aísla `HOME` y limpia variables de API para que la disponibilidad de
    modelos sea determinista.
  - Verifica que sin credenciales sólo aparezca `faux` y que `cycle_model`
    devuelva `null`.
  - Con `--api-key dummy`, verifica `get_available_models`, `set_model` a
    Anthropic, `cycle_model` a Haiku, `set_thinking_level high`, ciclo a un
    modelo OpenAI sin razonamiento (thinking `off`), vuelta a `faux`, modelo
    desconocido y error de credenciales faltantes.
  - Comprueba las entradas `model_change` y `thinking_level_change` en el JSONL.

## Pruebas

- `cli_rpc` cubre los escenarios anteriores y sigue pasando.
- `58` tests CTest (39 unitarios + 19 CLI).

## Divergencias

- No se implementan scopes de modelos (`--models`); `cycle_model` siempre
  recorre todos los modelos disponibles y reporta `isScoped:false`.
- `get_available_models` filtra por credenciales resolubles, no por una lista
  de proveedores configurados como `pi`. Los costos siguen en cero.
- El thinking level por modelo no se persiste en settings; se usa el default
  global o el nivel actual.
- `set_model` no persiste el modelo como default global (coherente con el
  `persist:false` de RPC en `pi`).
- La API C estable y los comandos de sesión (`new_session`, `switch_session`,
  `fork`, `clone`) siguen pendientes.

## Siguiente

1. Implementar los comandos de sesión y el resto de `bash`/`export_html`.
2. Extraer la API C estable en `include/tau/`.
3. Añadir backpressure explícito y cierre ordenado por señales.
