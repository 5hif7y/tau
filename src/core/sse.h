#ifndef TAU_CORE_SSE_H
#define TAU_CORE_SSE_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

#define TAU_SSE_DEFAULT_MAX_LINE (64u * 1024u)
#define TAU_SSE_DEFAULT_MAX_EVENT (1024u * 1024u)

typedef struct tau_sse {
	void *impl;
} tau_sse;

typedef struct {
	void (*on_event)(const char *event, const char *data, size_t data_len, void *ctx);
	void (*on_comment)(const char *text, size_t text_len, void *ctx);
	void (*on_retry)(uint64_t retry_ms, void *ctx);
	void (*on_id)(const char *id, size_t id_len, void *ctx);
} tau_sse_callbacks;

int tau_sse_init(tau_sse *sse, const tau_sse_callbacks *callbacks, void *ctx,
				 size_t max_line, size_t max_event, tau_err *err);
void tau_sse_free(tau_sse *sse);
int tau_sse_feed(tau_sse *sse, const char *data, size_t len, tau_err *err);
int tau_sse_end(tau_sse *sse, tau_err *err);

#endif
