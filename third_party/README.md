# Third-party dependencies

Vendored, pinned, and compiled as separate CMake targets. Files are copied
unmodified from the upstream release archives.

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
