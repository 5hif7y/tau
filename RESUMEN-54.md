# RESUMEN-54 - Ollama/llama.cpp de primera clase (models.json + keyless)

Fecha: 2026-11-04
Estado: implementado, verificado en local y publicado en `3df5979`. CI
pendiente de confirmar.

## Objetivo

Cerrar el punto 1 de `TODO.md`: usar Ollama y llama.cpp sin repetir
`--base-url`/`--api-key` en cada invocación y sin exigir una clave falsa.
DeepSeek ya estaba completo; el resto de servicios queda a futuro.

## Implementación

### `models.json`

- Nuevo `src/coding/models_config.c/.h`: carga un subconjunto compatible con el
  `models.json` de pi.
- Rutas: `$TAU_CODING_AGENT_DIR/models.json` (fallback `$PI_CODING_AGENT_DIR`,
  por defecto `~/.pi/agent/models.json`) y `<cwd>/.pi/models.json` **solo con
  project trust**. Las entradas de proyecto pisan a las globales.
- `.pi/models.json` se agregó a la lista de recursos que requieren trust; antes
  un proyecto podía inyectar endpoints sin aprobación.
- Forma soportada:
  ```json
  {"providers": {"ollama": {
    "baseUrl": "http://127.0.0.1:11434/v1",
    "api": "openai-completions",
    "apiKey": "$OLLAMA_API_KEY",
    "authHeader": false,
    "models": [{"id": "llama3.1", "name": "Llama 3.1",
                "contextWindow": 131072, "maxTokens": 8192,
                "reasoning": false, "input": ["text", "image"]}]
  }}}
  ```
- `api` validado: `openai-completions`, `openai-responses` o
  `anthropic-messages`.
- Límites por modelo: `contextWindow` (default 128k), `maxTokens` (16k),
  `reasoning`, `supportsTools`, `input` con `image`, y defaults de imagen
  (2000x2000, 4.5 MiB, JPEG 80).
- `apiKey`: literal o `$ENV`; `!cmd` se rechaza con error explícito.
- `authHeader` (default false): con `true` la clave se envía con el header
  nativo del API; sin él el modelo es keyless.

### Catálogo

- `tau_ai_catalog_add_custom`/`reset_custom`: entradas dinámicas con ownership
  propio. `find` prefiere las custom (pueden tapar una built-in), `search` y
  `models list` las incluyen sin duplicar las tapadas.
- `tau models list [query]` carga `models.json` antes de listar, respetando
  trust. Los modelos locales aparecen junto a los built-in.
- `--max-tokens` sigue ganando; si no se pasa, un modelo custom usa su
  `maxTokens` como default (los built-in conservan el default anterior).

### Keyless

- El header de autenticación se omite cuando la clave resuelta es vacía:
  - `openai-completions` no envía `Authorization`;
  - `anthropic-messages` no envía `x-api-key`;
  - `openai-responses` no envía `Authorization`.
- `--no-auth` fuerza el modo keyless para un `--base-url` ad-hoc.
- Para endpoints keyless, `openai-completions` omite
  `stream_options.include_usage` (extensión opcional que algunos servidores
  locales estrictos rechazan). Con clave se mantiene.
- CLI y RPC usan la clave del modelo custom (literal/`$ENV`) con precedencia
  `--api-key` > `--no-auth`/modelo > auth.json/env. `get_available_models`
  considera disponibles los modelos custom keyless.

## Uso

```sh
cat > ~/.pi/agent/models.json <<'EOF'
{"providers": {
  "ollama": {"baseUrl": "http://127.0.0.1:11434/v1",
             "api": "openai-completions",
             "models": [{"id": "llama3.1", "contextWindow": 131072,
                         "maxTokens": 8192}]},
  "llamacpp": {"baseUrl": "http://127.0.0.1:8080/v1",
               "api": "openai-completions",
               "models": [{"id": "local-model", "contextWindow": 32768,
                           "maxTokens": 4096}]}
}}
EOF
./build/tau models list ollama
./build/tau --print --model ollama/llama3.1 "hola"
./build/tau --print --model llamacpp/local-model "hola"
# ad-hoc, sin models.json
./build/tau --print --no-auth --model openai/llama3.1 \
    --base-url http://127.0.0.1:11434/v1 "hola"
```

## Publicación

Commit: `3df5979 feat: first-class Ollama/llama.cpp support via models.json`,
pusheado a `main`. Falta la confirmación de los seis jobs de CI.

## Tests

- `test_models_config` (75 checks): carga global, overrides de proyecto con y
  sin trust, defaults de límites, imágenes, `$ENV`, `authHeader` sin clave,
  JSON inválido, API no soportada y provider sin modelos.
- `test_openai`, `test_anthropic`, `test_openai_responses`: casos keyless que
  verifican que **no** se envía el header de auth; en OpenAI además que no se
  envía `stream_options`.
- `cli_models_local.sh`: `models list` con modelos globales y de proyecto,
  trust on/off, y que un modelo keyless/`--no-auth` falle por conexión y no por
  “missing API key”.
- Conteos: `test_openai` 164, `test_anthropic` 178,
  `test_openai_responses` 199, `test_models_config` 75.

## Verificación

- Debug GCC: 89/89 tests.
- Release GCC: 89/89.
- Clang ASan/UBSan+LSan (`ASAN_OPTIONS=detect_leaks=1`): 89/89.
- `TAU_WITH_LUA=OFF`: 86/86.
- `-Wall -Wextra -Werror`, sin warnings; `git diff --check` limpio.

## Límites aceptados (por ahora)

- `headers`, `compat`, `modelOverrides` y `oauth` de `models.json` se ignoran;
  `!command` en `apiKey` se rechaza. Los headers configurables son parte del
  punto 2 (paridad Anthropic).
- No se consulta `GET /v1/models`: los modelos locales se declaran. El
  descubrimiento automático queda como mejora opcional.
- Un `providers.<built-in>` con `baseUrl` solo afecta a los modelos declarados
  en su `models[]`; no redirige los modelos built-in existentes. Para Ollama/
  llama.cpp se declara un provider propio o se usa `--base-url`.
- La API C embebida no carga `models.json`; para keyless hay que seguir
  pasando una clave dummy (o usar la CLI/RPC).
- No hay smoke real con binarios de Ollama/llama.cpp en esta máquina; la
  compatibilidad se validó con un servidor OpenAI-compatible de prueba.

## Archivos principales

- `src/coding/models_config.c/.h`
- `src/ai/model.c/.h` (catálogo custom)
- `src/ai/openai.c`, `src/ai/anthropic.c`, `src/ai/openai_responses.c`
  (keyless)
- `src/cli/main.c`, `src/cli/rpc.c/.h` (`--no-auth`, `models.json`,
  `maxTokens`, carga de modelos)
- `src/coding/trust.c` (`models.json` requiere trust)
- `test/test_models_config.c`, `test/cli_models_local.sh`, tests keyless en los
  tres adaptadores
- `CMakeLists.txt`, `test/CMakeLists.txt`, `TODO.md`, `PLAN-1.md`,
  `docs/PORT-PLAN.md`, `README.md`
