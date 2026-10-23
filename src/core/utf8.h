#ifndef TAU_CORE_UTF8_H
#define TAU_CORE_UTF8_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

bool tau_utf8_valid(const char *data, size_t len);
int tau_utf8_decode(const char *data, size_t len, uint32_t *codepoint, size_t *consumed);
int tau_utf8_count(const char *data, size_t len, size_t *count, tau_err *err);

#endif
