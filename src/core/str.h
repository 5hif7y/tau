#ifndef TAU_CORE_STR_H
#define TAU_CORE_STR_H

#include <stddef.h>

#include "core/err.h"

typedef struct {
	char *data;
	size_t len;
	size_t cap;
} tau_str;

typedef struct {
	const char *data;
	size_t len;
} tau_view;

void tau_str_init(tau_str *s);
void tau_str_free(tau_str *s);
void tau_str_clear(tau_str *s);
int tau_str_reserve(tau_str *s, size_t cap, tau_err *err);
int tau_str_append(tau_str *s, const char *data, size_t len, tau_err *err);
int tau_str_append_cstr(tau_str *s, const char *cstr, tau_err *err);
int tau_str_appendf(tau_str *s, tau_err *err, const char *fmt, ...) TAU_PRINTF(3, 4);
int tau_str_set(tau_str *s, const char *data, size_t len, tau_err *err);
const char *tau_str_cstr(tau_str *s);

#endif
