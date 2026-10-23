#include "core/sse.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/buf.h"
#include "core/str.h"

typedef struct {
	tau_sse_callbacks callbacks;
	void *ctx;
	tau_buf line;
	tau_str data;
	tau_str event;
	tau_str id;
	size_t max_line;
	size_t max_event;
	bool has_data;
} tau_sse_impl;

static tau_sse_impl *sse_impl(tau_sse *sse) {
	return sse != NULL ? (tau_sse_impl *)sse->impl : NULL;
}

int tau_sse_init(tau_sse *sse, const tau_sse_callbacks *callbacks, void *ctx,
				 size_t max_line, size_t max_event, tau_err *err) {
	tau_sse_impl *impl;

	if (sse == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "sse", "null parser");
		return TAU_ERR_INVALID;
	}
	impl = (tau_sse_impl *)calloc(1, sizeof(*impl));
	if (impl == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "sse", "out of memory allocating parser");
		return TAU_ERR_NOMEM;
	}
	if (callbacks != NULL) {
		impl->callbacks = *callbacks;
	}
	impl->ctx = ctx;
	impl->max_line = max_line != 0 ? max_line : TAU_SSE_DEFAULT_MAX_LINE;
	impl->max_event = max_event != 0 ? max_event : TAU_SSE_DEFAULT_MAX_EVENT;
	tau_buf_init(&impl->line);
	tau_str_init(&impl->data);
	tau_str_init(&impl->event);
	tau_str_init(&impl->id);
	sse->impl = impl;
	return TAU_OK;
}

void tau_sse_free(tau_sse *sse) {
	tau_sse_impl *impl = sse_impl(sse);

	if (impl == NULL) {
		return;
	}
	tau_buf_free(&impl->line);
	tau_str_free(&impl->data);
	tau_str_free(&impl->event);
	tau_str_free(&impl->id);
	free(impl);
	sse->impl = NULL;
}

static bool field_eq(const char *field, size_t len, const char *name) {
	size_t name_len = strlen(name);

	return len == name_len && memcmp(field, name, len) == 0;
}

static int parse_retry(const char *value, size_t len, uint64_t *out) {
	uint64_t result = 0;
	size_t i;

	if (len == 0) {
		return 0;
	}
	for (i = 0; i < len; i++) {
		unsigned digit;

		if (value[i] < '0' || value[i] > '9') {
			return 0;
		}
		digit = (unsigned)(value[i] - '0');
		if (result > (UINT64_MAX - digit) / 10) {
			return 0;
		}
		result = (result * 10) + digit;
	}
	*out = result;
	return 1;
}

static int sse_dispatch(tau_sse_impl *impl, tau_err *err) {
	const char *event;

	(void)err;
	if (impl->has_data) {
		size_t len = impl->data.len;

		if (len > 0 && impl->data.data[len - 1] == '\n') {
			len--;
		}
		if (impl->data.data != NULL) {
			impl->data.data[len] = '\0';
		}
		event = impl->event.len != 0 ? impl->event.data : "message";
		if (impl->callbacks.on_event != NULL) {
			impl->callbacks.on_event(event, impl->data.data != NULL ? impl->data.data : "",
									 len, impl->ctx);
		}
	}
	tau_str_clear(&impl->data);
	tau_str_clear(&impl->event);
	impl->has_data = false;
	return TAU_OK;
}

static int sse_append_data(tau_sse_impl *impl, const char *value, size_t len, tau_err *err) {
	if (len == (size_t)-1 || len + 1 > impl->max_event ||
		impl->data.len > impl->max_event - len - 1) {
		tau_err_set(err, TAU_ERR_PARSE, "sse", "event data exceeds %zu bytes", impl->max_event);
		return TAU_ERR_PARSE;
	}
	if (tau_str_append(&impl->data, value, len, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (tau_str_append(&impl->data, "\n", 1, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	impl->has_data = true;
	return TAU_OK;
}

static int sse_process_line(tau_sse_impl *impl, const char *line, size_t len, tau_err *err) {
	const char *colon;
	size_t field_len;
	const char *value = NULL;
	size_t value_len = 0;

	if (len == 0) {
		return sse_dispatch(impl, err);
	}
	if (line[0] == ':') {
		if (impl->callbacks.on_comment != NULL) {
			impl->callbacks.on_comment(line + 1, len - 1, impl->ctx);
		}
		return TAU_OK;
	}
	colon = (const char *)memchr(line, ':', len);
	if (colon != NULL) {
		field_len = (size_t)(colon - line);
		value = colon + 1;
		value_len = len - field_len - 1;
	} else {
		field_len = len;
	}
	if (value != NULL && value_len > 0 && value[0] == ' ') {
		value++;
		value_len--;
	}
	if (field_eq(line, field_len, "data")) {
		return sse_append_data(impl, value != NULL ? value : "", value_len, err);
	}
	if (field_eq(line, field_len, "event")) {
		if (value != NULL && value_len != 0) {
			if (tau_str_set(&impl->event, value, value_len, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		} else {
			tau_str_clear(&impl->event);
		}
		return TAU_OK;
	}
	if (field_eq(line, field_len, "id")) {
		if (value != NULL && value_len != 0) {
			if (tau_str_set(&impl->id, value, value_len, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			if (impl->callbacks.on_id != NULL) {
				impl->callbacks.on_id(impl->id.data, impl->id.len, impl->ctx);
			}
		}
		return TAU_OK;
	}
	if (field_eq(line, field_len, "retry")) {
		uint64_t retry_ms = 0;

		if (value != NULL && parse_retry(value, value_len, &retry_ms) &&
			impl->callbacks.on_retry != NULL) {
			impl->callbacks.on_retry(retry_ms, impl->ctx);
		}
		return TAU_OK;
	}
	return TAU_OK;
}

static int sse_process_buffered_line(tau_sse_impl *impl, tau_err *err) {
	size_t len = impl->line.len;

	if (len > 0 && impl->line.data[len - 1] == '\r') {
		len--;
	}
	return sse_process_line(impl, (const char *)impl->line.data, len, err);
}

int tau_sse_feed(tau_sse *sse, const char *data, size_t len, tau_err *err) {
	tau_sse_impl *impl = sse_impl(sse);
	size_t offset = 0;

	if (impl == NULL || (data == NULL && len != 0)) {
		tau_err_set(err, TAU_ERR_INVALID, "sse", "invalid feed parameters");
		return TAU_ERR_INVALID;
	}
	while (offset < len) {
		const char *newline = (const char *)memchr(data + offset, '\n', len - offset);
		size_t chunk = newline != NULL ? (size_t)(newline - (data + offset)) : len - offset;

		if (impl->line.len > impl->max_line || chunk > impl->max_line - impl->line.len) {
			tau_err_set(err, TAU_ERR_PARSE, "sse", "line exceeds %zu bytes", impl->max_line);
			return TAU_ERR_PARSE;
		}
		if (tau_buf_append(&impl->line, data + offset, chunk, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		if (newline == NULL) {
			return TAU_OK;
		}
		if (sse_process_buffered_line(impl, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_PARSE;
		}
		tau_buf_clear(&impl->line);
		offset += chunk + 1;
	}
	return TAU_OK;
}

int tau_sse_end(tau_sse *sse, tau_err *err) {
	tau_sse_impl *impl = sse_impl(sse);

	if (impl == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "sse", "uninitialized parser");
		return TAU_ERR_INVALID;
	}
	if (impl->line.len != 0) {
		if (sse_process_buffered_line(impl, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_PARSE;
		}
		tau_buf_clear(&impl->line);
	}
	return sse_dispatch(impl, err);
}
