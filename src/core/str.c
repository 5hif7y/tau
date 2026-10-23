#include "core/str.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void tau_str_init(tau_str *s) {
	s->data = NULL;
	s->len = 0;
	s->cap = 0;
}

void tau_str_free(tau_str *s) {
	if (s == NULL) {
		return;
	}
	free(s->data);
	s->data = NULL;
	s->len = 0;
	s->cap = 0;
}

void tau_str_clear(tau_str *s) {
	if (s == NULL) {
		return;
	}
	s->len = 0;
	if (s->data != NULL) {
		s->data[0] = '\0';
	}
}

int tau_str_reserve(tau_str *s, size_t cap, tau_err *err) {
	char *next;
	size_t new_cap;

	if (s == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "str", "null string");
		return TAU_ERR_INVALID;
	}
	if (cap <= s->cap) {
		return TAU_OK;
	}
	new_cap = s->cap != 0 ? s->cap : 32;
	while (new_cap < cap) {
		if (new_cap > (SIZE_MAX / 2)) {
			tau_err_set(err, TAU_ERR_NOMEM, "str", "string capacity overflow");
			return TAU_ERR_NOMEM;
		}
		new_cap *= 2;
	}
	next = (char *)realloc(s->data, new_cap + 1);
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "str", "out of memory growing string to %zu bytes", new_cap + 1);
		return TAU_ERR_NOMEM;
	}
	s->data = next;
	s->cap = new_cap;
	if (s->len == 0) {
		s->data[0] = '\0';
	}
	return TAU_OK;
}

int tau_str_append(tau_str *s, const char *data, size_t len, tau_err *err) {
	int rc;

	if (len == 0) {
		return TAU_OK;
	}
	if (data == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "str", "null source");
		return TAU_ERR_INVALID;
	}
	if (s->len > SIZE_MAX - len) {
		tau_err_set(err, TAU_ERR_NOMEM, "str", "string length overflow");
		return TAU_ERR_NOMEM;
	}
	rc = tau_str_reserve(s, s->len + len, err);
	if (rc != TAU_OK) {
		return rc;
	}
	memcpy(s->data + s->len, data, len);
	s->len += len;
	s->data[s->len] = '\0';
	return TAU_OK;
}

int tau_str_append_cstr(tau_str *s, const char *cstr, tau_err *err) {
	if (cstr == NULL) {
		return TAU_OK;
	}
	return tau_str_append(s, cstr, strlen(cstr), err);
}

int tau_str_appendf(tau_str *s, tau_err *err, const char *fmt, ...) {
	va_list args;
	va_list measure;
	int needed;

	if (fmt == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "str", "null format");
		return TAU_ERR_INVALID;
	}
	va_start(args, fmt);
	va_copy(measure, args);
	needed = vsnprintf(NULL, 0, fmt, measure);
	va_end(measure);
	if (needed < 0) {
		va_end(args);
		tau_err_set(err, TAU_ERR_INVALID, "str", "failed to format string");
		return TAU_ERR_INVALID;
	}
	if ((size_t)needed > SIZE_MAX - s->len) {
		va_end(args);
		tau_err_set(err, TAU_ERR_NOMEM, "str", "string length overflow");
		return TAU_ERR_NOMEM;
	}
	if (tau_str_reserve(s, s->len + (size_t)needed, err) != TAU_OK) {
		va_end(args);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	(void)vsnprintf(s->data + s->len, (size_t)needed + 1, fmt, args);
	va_end(args);
	s->len += (size_t)needed;
	return TAU_OK;
}

int tau_str_set(tau_str *s, const char *data, size_t len, tau_err *err) {
	s->len = 0;
	if (s->data != NULL) {
		s->data[0] = '\0';
	}
	return tau_str_append(s, data, len, err);
}

const char *tau_str_cstr(tau_str *s) {
	if (s == NULL || s->data == NULL) {
		return "";
	}
	return s->data;
}
