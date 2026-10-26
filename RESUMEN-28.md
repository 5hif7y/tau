# Resumen 28 - RPC `export_html`

Fecha: 2026-10-26

## Objetivo

Agregar el comando RPC `export_html` con un export estático de la sesión y
cobertura determinista, dejando documentada la brecha de paridad con `pi`.

## Implementación

- Nuevo módulo `src/coding/export_html.[ch]` con `tau_export_html`.
- Rechaza sesiones en memoria con `Cannot export in-memory session to HTML` y
  sesiones cuyo archivo aún no existe con
  `Nothing to export yet - start a conversation first`, igual que `pi`.
- Resuelve `outputPath` relativo contra el cwd del proceso y expande `~`.
  Sin `outputPath`, usa `tau-session-<session-basename>.html` en el cwd.
- Genera un documento HTML autocontenido con CSS embebido y metadatos de
  sesión: id, nombre, cwd y rama activa.
- Renderiza mensajes de usuario/asistente/tool result, bloques de thinking,
  tool calls con argumentos, imágenes como referencia y entradas de
  compactación. Todo el texto y los argumentos se escapan para HTML.
- Escribe el archivo con modo `0600` y devuelve la ruta absoluta en
  `data.path`.
- `rpc_export_html` acepta `outputPath` opcional y responde con
  `success:true`/`data.path` o el error correspondiente.

## Tests

- `test_export_html`: 43 checks. Cubre ruta por defecto, ruta relativa, ruta
  absoluta, escape de texto/argumentos, tool calls, nombre de sesión, sesión en
  memoria y sesión aún no escrita.
- `cli_rpc`: cubre export con ruta absoluta, ruta por defecto, ruta relativa,
  contenido escapado, error de sesión en memoria y error de sesión vacía.
- Matriz completa: 60 tests CTest pasan en Debug GCC, Release GCC, Debug Clang,
  GCC ASan/UBSan+LSan y Clang ASan/UBSan+LSan.

## Divergencias

- El export es un transcript estático de la rama activa, no el template
  interactivo de `pi` con JS, árbol completo, temas, Markdown ni renderers de
  tools personalizados.
- No se incluyen metadatos de system prompt, tools, modelos por entrada ni
  assets externos.
- Las imágenes se muestran como referencia de MIME, no embebidas.
- El archivo se escribe con modo `0600`; `pi` usa el modo por defecto del
  proceso.
- El nombre por defecto usa el prefijo `tau-session-` y el basename del archivo
  de sesión.

## Pendientes relacionados

1. Exportar el árbol completo y entradas no activas.
2. Portar el template/JS, temas, Markdown y renderers de tools.
3. Incluir system prompt, tools y metadatos de modelos.
4. Decidir si el modo `0600` debe ser configurable.
