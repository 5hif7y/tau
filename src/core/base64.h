#ifndef TAU_CORE_BASE64_H
#define TAU_CORE_BASE64_H

#include <stddef.h>

#include "core/buf.h"
#include "core/err.h"
#include "core/str.h"

int tau_base64_encode(const void *data, size_t len, tau_str *out, tau_err *err);
int tau_base64_decode(const char *text, size_t len, tau_buf *out, tau_err *err);

#endif
