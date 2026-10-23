# RESUMEN-3 - Continuación de M2

Fecha: 2026-10-23
Repositorio: `/home/shifty/AI-DEV/pi-port/tau`
Referencia de origen: `/home/shifty/AI-DEV/pi-port/pi` (commit `42cb822f1`)

## 1. Punto de partida

`RESUMEN-2.md` se escribió al cerrar el adaptador OpenAI. En ese momento:

- `HEAD` era `e32a159` (`feat: add streaming OpenAI Completions adapter`).
- El árbol estaba limpio.
- La suite tenía 30 tests verdes en cuatro configuraciones.
- Seguían pendientes de M2: vtable/registro de proveedores, storage de auth
  `0600` y `tau --print`.

Después de `RESUMEN-2.md` se implementó el resto de ese bloque de M2. Este
documento cubre exactamente ese tramo: desde el cierre de OpenAI hasta el
commit funcional `3a03185`.

## 2. Vtable y registro de proveedores

Archivos nuevos:

- `src/ai/provider.h`
- `src/ai/provider.c`
- `test/test_provider.c`

Diseño:

- `tau_ai_provider` contiene `api`, `state` y una función `stream` con firma
  `(state, request, base_url, on_event, ctx, err)`.
- `tau_ai_provider_find(api)` busca por API string en una tabla estática:
  `anthropic-messages` y `openai-completions`.
- `tau_ai_provider_faux(faux)` devuelve un proveedor con estado
  `tau_ai_faux *`; `faux` no está en la tabla estática porque necesita
  configuración por instancia.
- `tau_ai_provider_stream()` valida provider, request y callback, y despacha.
- Los wrappers traducen `tau_ai_request` a las opciones específicas de
  Anthropic/OpenAI. El wrapper de OpenAI también pasa `thinking_level`.

Tests:

- Lookup de APIs conocidas y desconocidas.
- Manejo de provider/request/callback nulos.
- Dispatch de `faux`.
- Dispatch HTTP real contra servidores locales OpenAI y Anthropic, verificando
  path, texto y stop reason.

## 3. Storage de auth en archivo

Se extendió `src/ai/auth.[ch]` sin romper la API histórica:

- `tau_ai_auth_resolve()` conserva la precedencia explícita > env.
- `tau_ai_auth_resolve_with_file()` usa explícita > archivo > env.
- `tau_ai_auth_resolve_default()` usa `~/.pi/agent/auth.json`.
- `tau_ai_auth_default_path()` construye la ruta por defecto.
- `tau_ai_auth_read_file()` lee una credencial `api_key` por proveedor.
- `tau_ai_auth_store_key()` escribe/actualiza una credencial y preserva las
  entradas de otros proveedores.

Formato del archivo:

```json
{
  "anthropic": {
    "type": "api_key",
    "key": "..."
  }
}
```

Seguridad:

- El directorio padre se crea con modo `0700`.
- El archivo se escribe con modo `0600`.
- Si el archivo ya existía, `tau_fs_write_file_mode()` fuerza el modo pedido.
- No se loguean claves.

Helpers nuevos en `src/platform/fs.h` y `src/platform/posix/fs.c`:

- `tau_fs_mkdir_p_mode(path, mode, err)`.
- `tau_fs_write_file_mode(path, data, len, mode, err)`.

Tests de `test_auth.c`:

- Precedencia explícita > archivo > env.
- Fallback a env cuando falta el archivo.
- Persistencia de Anthropic y OpenAI en el mismo archivo.
- Modos `0700` del directorio y `0600` del archivo.
- Rechazo de claves vacías.

## 4. `tau --print`

Implementado en `src/cli/main.c`.

Opciones:

- `-p` / `--print`
- `--model provider/id[:thinking]`
- `--system`
- `--max-tokens`
- `--api-key`
- `--base-url`
- `--faux-text`

Comportamiento:

- Sin `--model` usa `tau_ai_catalog_default()`.
- Usa `tau_ai_provider_find()` para Anthropic/OpenAI y
  `tau_ai_provider_faux()` para `faux`.
- Para proveedores reales resuelve la clave con
  `tau_ai_auth_resolve_default()`.
- `faux` responde `"faux response"` salvo que se pase `--faux-text`.
- Solo imprime el texto final del assistant; los errores van a stderr.
- Agrega salto de línea final si el texto no termina en uno.
- Stop `length`, `error`, `aborted`, stream sin `done` o error de provider
  producen salida no cero.
- Código 2 para uso inválido; código 1 para error de provider/configuración.

Tests CLI:

- `cli_print_faux`
- `cli_print_usage`

## 5. Thinking request-side

Anthropic:

- `thinking_level` agrega:
  `"thinking":{"type":"enabled","budget_tokens":N,"display":"summarized"}`.
- Presupuestos: minimal 1024, low 2048, medium 8192, high/xhigh/max 16384.
- El presupuesto se recorta para dejar al menos 1024 tokens de respuesta.
- Si `max_tokens <= 1024`, no se envía thinking.

OpenAI Completions:

- `thinking_level` agrega `reasoning_effort`.
- `minimal`, `low`, `medium`, `high` se envían tal cual.
- `xhigh` y `max` se mapean a `high`.
- `off` no agrega el campo.

Tests:

- `test_anthropic` verifica `max_tokens`, objeto `thinking` y
  `budget_tokens`.
- `test_openai` verifica `reasoning_effort:high` para `max`.

## 6. Documentación actualizada

- `README.md`: estado de M2, uso de `--print`, auth file, 33 tests.
- `PLAN-1.md`: registry, auth `0600`, `--print` y 33 tests; pendientes
  actualizados.
- `RESUMEN-1.md`: nota histórica y puntero a `RESUMEN-2.md`.
- `RESUMEN-2.md`: cierre de OpenAI y sección 11 con el trabajo posterior.
- `docs/PORT-PLAN.md`: progreso de M2, registry, auth file, `--print`,
  thinking request-side y pendientes.
- `RESUMEN-3.md`: este documento.

## 7. Verificación

Comandos ejecutados:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j4
ctest --test-dir build --output-on-failure

cmake --build build-release -j4
ctest --test-dir build-release --output-on-failure

cmake --build build-clang -j4
ctest --test-dir build-clang --output-on-failure

cmake --build build-san -j4
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-san --output-on-failure
```

Resultado: **33/33** en Debug GCC, Release GCC, Debug Clang y
ASan/UBSan+LSan con `detect_leaks=1`.

Los tests usan solo servidores locales `127.0.0.1`; no hay red externa.

## 8. Commit

El bloque funcional se cerró en:

- `3a03185` - `feat: add provider registry, auth file, and print mode`

Incluye 21 archivos, `src/ai/provider.[ch]`, `test/test_provider.c`, auth file,
`--print`, thinking request-side, tests y documentación.

Este resumen se agrega en un commit `docs` posterior para no dejar el hash del
commit funcional fuera del documento.

## 9. Estado y próximos pasos

Estado actual:

- M2 casi completo: faltan `--mode json`, retries/backoff y fixtures de wire
  adicionales.
- `--mode json` se difiere porque el formato de `pi` requiere header de sesión
  y eventos de agente; implementarlo solo con eventos crudos del provider
  rompería compatibilidad.
- Siguiente hito: M3 (agent core) según `docs/PORT-PLAN.md`.

Para retomar rápido:

1. Leer `AGENTS.md`, `RESUMEN-2.md`, este archivo y `docs/PORT-PLAN.md`.
2. `git status` y `git log --oneline -3`.
3. Continuar con retries/backoff o iniciar M3.
