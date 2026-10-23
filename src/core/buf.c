#include "core/buf.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

void tau_buf_init(tau_buf *b) {
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

void tau_buf_free(tau_buf *b) {
	if (b == NULL) {
		return;
	}
	free(b->data);
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

void tau_buf_clear(tau_buf *b) {
	if (b == NULL) {
		return;
	}
	b->len = 0;
}

int tau_buf_reserve(tau_buf *b, size_t cap, tau_err *err) {
	unsigned char *next;
	size_t new_cap;

	if (b == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "buf", "null buffer");
		return TAU_ERR_INVALID;
	}
	if (cap <= b->cap) {
		return TAU_OK;
	}
	new_cap = b->cap != 0 ? b->cap : 64;
	while (new_cap < cap) {
		if (new_cap > (SIZE_MAX / 2)) {
			tau_err_set(err, TAU_ERR_NOMEM, "buf", "buffer capacity overflow");
			return TAU_ERR_NOMEM;
		}
		new_cap *= 2;
	}
	next = (unsigned char *)realloc(b->data, new_cap);
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "buf", "out of memory growing buffer to %zu bytes", new_cap);
		return TAU_ERR_NOMEM;
	}
	b->data = next;
	b->cap = new_cap;
	return TAU_OK;
}

int tau_buf_append(tau_buf *b, const void *data, size_t len, tau_err *err) {
	if (len == 0) {
		return TAU_OK;
	}
	if (data == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "buf", "null source");
		return TAU_ERR_INVALID;
	}
	if (b->len > SIZE_MAX - len) {
		tau_err_set(err, TAU_ERR_NOMEM, "buf", "buffer length overflow");
		return TAU_ERR_NOMEM;
	}
	if (tau_buf_reserve(b, b->len + len, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	memcpy(b->data + b->len, data, len);
	b->len += len;
	return TAU_OK;
}

void tau_buf_consume(tau_buf *b, size_t len) {
	if (b == NULL || len == 0) {
		return;
	}
	if (len >= b->len) {
		b->len = 0;
		return;
	}
	memmove(b->data, b->data + len, b->len - len);
	b->len -= len;
}
