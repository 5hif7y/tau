#include "core/stream.h"

#include <stdlib.h>

typedef struct {
	void **items;
	size_t cap;
	size_t head;
	size_t len;
	bool closed;
	tau_stream_destroy_fn destroy;
} tau_stream_impl;

static tau_stream_impl *stream_impl(tau_stream *stream) {
	return stream != NULL ? (tau_stream_impl *)stream->impl : NULL;
}

static tau_stream_impl *stream_impl_const(const tau_stream *stream) {
	union {
		const void *readonly;
		void *writable;
	} cast;

	if (stream == NULL) {
		return NULL;
	}
	cast.readonly = stream->impl;
	return (tau_stream_impl *)cast.writable;
}

int tau_stream_init(tau_stream *stream, size_t capacity, tau_stream_destroy_fn destroy, tau_err *err) {
	tau_stream_impl *impl;

	if (stream == NULL || capacity == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "stream", "invalid stream parameters");
		return TAU_ERR_INVALID;
	}
	impl = (tau_stream_impl *)calloc(1, sizeof(*impl));
	if (impl == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "stream", "out of memory allocating stream");
		return TAU_ERR_NOMEM;
	}
	impl->items = (void **)calloc(capacity, sizeof(*impl->items));
	if (impl->items == NULL) {
		free(impl);
		tau_err_set(err, TAU_ERR_NOMEM, "stream", "out of memory allocating stream buffer");
		return TAU_ERR_NOMEM;
	}
	impl->cap = capacity;
	impl->destroy = destroy;
	stream->impl = impl;
	return TAU_OK;
}

void tau_stream_free(tau_stream *stream) {
	tau_stream_impl *impl = stream_impl(stream);
	void *event;

	if (impl == NULL) {
		return;
	}
	while (tau_stream_pop(stream, &event)) {
		if (impl->destroy != NULL) {
			impl->destroy(event);
		}
	}
	free(impl->items);
	free(impl);
	stream->impl = NULL;
}

int tau_stream_push(tau_stream *stream, void *event, tau_err *err) {
	tau_stream_impl *impl = stream_impl(stream);
	size_t slot;

	if (impl == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "stream", "uninitialized stream");
		return TAU_ERR_INVALID;
	}
	if (impl->closed) {
		tau_err_set(err, TAU_ERR_STATE, "stream", "stream is closed");
		return TAU_ERR_STATE;
	}
	if (impl->len == impl->cap) {
		tau_err_set(err, TAU_ERR_AGAIN, "stream", "stream buffer is full");
		return TAU_ERR_AGAIN;
	}
	slot = (impl->head + impl->len) % impl->cap;
	impl->items[slot] = event;
	impl->len++;
	return TAU_OK;
}

bool tau_stream_pop(tau_stream *stream, void **event) {
	tau_stream_impl *impl = stream_impl(stream);

	if (impl == NULL || event == NULL || impl->len == 0) {
		return false;
	}
	*event = impl->items[impl->head];
	impl->items[impl->head] = NULL;
	impl->head = (impl->head + 1) % impl->cap;
	impl->len--;
	return true;
}

void tau_stream_close(tau_stream *stream) {
	tau_stream_impl *impl = stream_impl(stream);

	if (impl != NULL) {
		impl->closed = true;
	}
}

bool tau_stream_is_closed(const tau_stream *stream) {
	tau_stream_impl *impl = stream_impl_const(stream);

	return impl != NULL && impl->closed;
}

size_t tau_stream_len(const tau_stream *stream) {
	tau_stream_impl *impl = stream_impl_const(stream);

	return impl != NULL ? impl->len : 0;
}

void tau_stream_drain(tau_stream *stream, tau_stream_sink_fn sink, void *ctx) {
	tau_stream_impl *impl = stream_impl(stream);
	void *event;

	if (impl == NULL) {
		return;
	}
	while (tau_stream_pop(stream, &event)) {
		if (sink != NULL) {
			sink(event, ctx);
		} else if (impl->destroy != NULL) {
			impl->destroy(event);
		}
	}
}
