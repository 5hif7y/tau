#include "core/stream.h"
#include "test.h"

#include <stdlib.h>

static int destroyed = 0;

static void destroy_int(void *event) {
	destroyed++;
	free(event);
}

static int *make_int(int value) {
	int *number = (int *)malloc(sizeof(*number));

	TAU_CHECK(number != NULL);
	if (number != NULL) {
		*number = value;
	}
	return number;
}

static void test_fifo_backpressure(void) {
	tau_stream stream;
	tau_err err;
	void *event = NULL;
	int *a;
	int *b;
	int *c;
	int *d;

	destroyed = 0;
	TAU_CHECK_INT_EQ(tau_stream_init(&stream, 2, destroy_int, &err), TAU_OK);
	a = make_int(1);
	b = make_int(2);
	c = make_int(3);
	d = make_int(4);
	TAU_CHECK_INT_EQ(tau_stream_push(&stream, a, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_stream_push(&stream, b, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_stream_push(&stream, c, &err), TAU_ERR_AGAIN);
	TAU_CHECK_INT_EQ(tau_stream_len(&stream), 2);
	TAU_CHECK(tau_stream_pop(&stream, &event));
	TAU_CHECK_INT_EQ(*(int *)event, 1);
	free(event);
	TAU_CHECK_INT_EQ(tau_stream_push(&stream, c, &err), TAU_OK);
	TAU_CHECK(tau_stream_pop(&stream, &event));
	TAU_CHECK_INT_EQ(*(int *)event, 2);
	free(event);
	TAU_CHECK(tau_stream_pop(&stream, &event));
	TAU_CHECK_INT_EQ(*(int *)event, 3);
	free(event);
	TAU_CHECK(!tau_stream_pop(&stream, &event));
	tau_stream_close(&stream);
	TAU_CHECK(tau_stream_is_closed(&stream));
	TAU_CHECK_INT_EQ(tau_stream_push(&stream, d, &err), TAU_ERR_STATE);
	tau_stream_free(&stream);
	TAU_CHECK_INT_EQ(destroyed, 0);
	free(d);
}

typedef struct {
	int count;
	int sum;
} drain_ctx;

static void drain_sink(void *event, void *ctx) {
	drain_ctx *state = (drain_ctx *)ctx;

	state->count++;
	state->sum += *(int *)event;
	free(event);
}

static void test_drain(void) {
	tau_stream stream;
	tau_err err;
	drain_ctx state = {0, 0};

	TAU_CHECK_INT_EQ(tau_stream_init(&stream, 4, destroy_int, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_stream_push(&stream, make_int(1), &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_stream_push(&stream, make_int(2), &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_stream_push(&stream, make_int(3), &err), TAU_OK);
	tau_stream_drain(&stream, drain_sink, &state);
	TAU_CHECK_INT_EQ(state.count, 3);
	TAU_CHECK_INT_EQ(state.sum, 6);
	TAU_CHECK_INT_EQ(tau_stream_len(&stream), 0);
	tau_stream_free(&stream);
}

static void test_invalid(void) {
	tau_stream stream;
	tau_err err;

	TAU_CHECK_INT_EQ(tau_stream_init(&stream, 0, NULL, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_stream_push(NULL, NULL, &err), TAU_ERR_INVALID);
	TAU_CHECK(!tau_stream_pop(NULL, NULL));
	tau_stream_close(NULL);
	TAU_CHECK(!tau_stream_is_closed(NULL));
	TAU_CHECK_INT_EQ(tau_stream_len(NULL), 0);
	tau_stream_drain(NULL, NULL, NULL);
	tau_stream_free(NULL);
}

int main(void) {
	test_fifo_backpressure();
	test_drain();
	test_invalid();
	TAU_TEST_REPORT("test_stream");
}
