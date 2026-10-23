#ifndef TAU_CORE_BUF_H
#define TAU_CORE_BUF_H

#include <stddef.h>

#include "core/err.h"

typedef struct {
	unsigned char *data;
	size_t len;
	size_t cap;
} tau_buf;

void tau_buf_init(tau_buf *b);
void tau_buf_free(tau_buf *b);
void tau_buf_clear(tau_buf *b);
int tau_buf_reserve(tau_buf *b, size_t cap, tau_err *err);
int tau_buf_append(tau_buf *b, const void *data, size_t len, tau_err *err);
void tau_buf_consume(tau_buf *b, size_t len);

#endif
