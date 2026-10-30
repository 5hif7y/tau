# TODO - pendientes de tau

Fecha: 2026-10-29
Estado: M0-M5 completados para el alcance non-interactive. Commit publicado:
`3a62d7a`. CI verde en los seis jobs (Linux gcc/clang Debug y Release,
Linux clang ASan/UBSan y macOS clang).

Este archivo es la lista operativa y transparente de lo que falta. El detalle
de diseño y las divergencias aceptadas están en `docs/PORT-PLAN.md`; el plan de
reanudación está en `PLAN-1.md`.

## Hecho y verificado

- `--print`, `--mode json`, RPC JSONL y API C embebida.
- Adjuntos `@file` de texto e imágenes en `--print`/`--mode json`.
- Imágenes base64 normalizadas/redimensionadas en RPC y API C.
- Providers personalizados en la API C con respuesta completa.
- Interop con el `RpcClient` real de pi mediante shim stdio.
- 74/74 tests en local (69 base + 4 Python + `cli_rpc_pi_client`).
- CI Linux y macOS verde para `3a62d7a`.

## Límites aceptados (no son pendientes)

- **WebP sobredimensionado**: se omite con un hint. `stb` no decodifica WebP,
  así que no se puede redimensionar sin agregar otra dependencia. Decisión
  definitiva (2026-10-29).

## Pendientes opcionales non-interactive

Ordenados por impacto. Ninguno bloquea el alcance actual.

1. **stdout no bloqueante**: agregar un escritor con cola para que un
   consumidor lento no detenga el agente. Hoy el pipe bloquea.
2. **Tools asíncronas**: API de callbacks asíncronos para overlap real. Hoy los
   callbacks C son síncronos y sólo se conserva el orden de eventos de `pi`.
3. **Streaming de providers personalizados**: emitir deltas de tokens en la API
   C en vez de una respuesta completa.
4. **Extensiones**: `extension_ui_*` y compatibilidad con extensiones
   TypeScript, sólo si se decide incorporarlas al alcance.

## Siguiente hito

5. **M6 (TUI)**: retomar después de validar o aceptar los pendientes
   anteriores.

## Verificación

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure

# Sanitizers
cmake -S . -B build-san -DTAU_SANITIZE=ON -DCMAKE_C_COMPILER=clang
cmake --build build-san -j
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-san --output-on-failure
```

## Documentos relacionados

- `PLAN-1.md`: plan de acción inmediato y checklist histórico.
- `docs/PORT-PLAN.md`: plan completo M0-M9 y divergencias aceptadas.
- `README.md`: superficie de usuario y límites.
- `RESUMEN-43.md`: último resumen de implementación.
