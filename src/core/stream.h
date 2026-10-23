#ifndef TAU_CORE_STREAM_H
#define TAU_CORE_STREAM_H

#include <stdbool.h>
#include <stddef.h>

#include "core/err.h"

typedef struct tau_stream {
	void *impl;
} tau_stream;

typedef void (*tau_stream_destroy_fn)(void *event);
typedef void (*tau_stream_sink_fn)(void *event, void *ctx);

int tau_stream_init(tau_stream *stream, size_t capacity, tau_stream_destroy_fn destroy, tau_err *err);
void tau_stream_free(tau_stream *stream);
int tau_stream_push(tau_stream *stream, void *event, tau_err *err);
bool tau_stream_pop(tau_stream *stream, void **event);
void tau_stream_close(tau_stream *stream);
bool tau_stream_is_closed(const tau_stream *stream);
size_t tau_stream_len(const tau_stream *stream);
void tau_stream_drain(tau_stream *stream, tau_stream_sink_fn sink, void *ctx);

#endif
