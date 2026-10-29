# Third-party dependencies

Vendored, pinned, and compiled as separate CMake targets. Upstream headers and
sources are copied unmodified. The small `*_impl.c` files in
`third_party/stb/` are tau-owned translation units that only define the stb
implementation macros and include the pinned headers.

## yyjson 0.10.0

- Upstream: https://github.com/ibireme/yyjson
- Archive: https://github.com/ibireme/yyjson/archive/refs/tags/0.10.0.tar.gz
- SHA-256 (archive): `0d901cb2c45c5586e3f3a4245e58c2252d6b24bf4b402723f6179523d389b165`
- License: MIT (`third_party/yyjson/LICENSE`)
- Files: `yyjson.c`, `yyjson.h`

Used for JSON parsing and, until the byte-compatible session writer lands, for
generic JSON serialization.

## utf8proc 2.9.0

- Upstream: https://github.com/JuliaStrings/utf8proc
- Archive: https://github.com/JuliaStrings/utf8proc/archive/refs/tags/v2.9.0.tar.gz
- SHA-256 (archive): `18c1626e9fc5a2e192311e36b3010bfc698078f692888940f1fa150547abb0c1`
- License: MIT (`third_party/utf8proc/LICENSE.md`)
- Files: `utf8proc.c`, `utf8proc.h`, `utf8proc_data.c`

Used for UTF-8 validation, decoding, and codepoint counting.

## stb image libraries

- Upstream: https://github.com/nothings/stb
- Commit: `003501f6d7a8668ce8b6d875e34dd97ad0d5d5b5`
- License: MIT or public domain (`third_party/stb/LICENSE`)
- Files:
  - `stb_image.h` v2.30, SHA-256
    `594c2fe35d49488b4382dbfaec8f98366defca819d916ac95becf3e75f4200b3`
  - `stb_image_resize2.h` v2.18, SHA-256
    `771c1eb7193fe0682f7cadd6040e906ce625d32cba311e2274c6b09a2875179e`
  - `stb_image_write.h` v1.16, SHA-256
    `cbd5f0ad7a9cf4468affb36354a1d2338034f2c12473cf1a8e32053cb6914a05`
- tau-owned implementation units: `stb_image_impl.c`,
  `stb_image_resize2_impl.c`, `stb_image_write_impl.c`

Used to decode PNG/JPEG/GIF/BMP, resize images, and re-encode PNG/JPEG for
inline provider payloads. WebP is passed through unchanged when it is already
within the model limits; stb cannot resize WebP, so an oversized WebP is
omitted with a hint instead of being decoded.

The `tau_stb` target is built without tau's strict warning flags. Under
`TAU_SANITIZE`, AddressSanitizer stays enabled, but UndefinedBehaviorSanitizer
is disabled for this target because the upstream JPEG writer intentionally
relies on two's-complement signed shifts.
