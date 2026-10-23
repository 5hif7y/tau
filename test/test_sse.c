#include "core/sse.h"
#include "test.h"

#include <stdint.h>
#include <string.h>

typedef struct {
	int events;
	char event[64];
	char data[256];
	size_t data_len;
	int comments;
	char comment[64];
	int retries;
	uint64_t retry_ms;
	int ids;
	char id[64];
} sse_ctx;

static void copy_text(char *dst, size_t cap, const char *src, size_t len) {
	size_t count;

	if (cap == 0) {
		return;
	}
	count = len < cap - 1 ? len : cap - 1;
	if (count != 0) {
		memcpy(dst, src, count);
	}
	dst[count] = '\0';
}

static void on_event(const char *event, const char *data, size_t data_len, void *ctx) {
	sse_ctx *state = (sse_ctx *)ctx;

	state->events++;
	copy_text(state->event, sizeof(state->event), event, strlen(event));
	copy_text(state->data, sizeof(state->data), data, data_len);
	state->data_len = data_len;
}

static void on_comment(const char *text, size_t text_len, void *ctx) {
	sse_ctx *state = (sse_ctx *)ctx;

	state->comments++;
	copy_text(state->comment, sizeof(state->comment), text, text_len);
}

static void on_retry(uint64_t retry_ms, void *ctx) {
	sse_ctx *state = (sse_ctx *)ctx;

	state->retries++;
	state->retry_ms = retry_ms;
}

static void on_id(const char *id, size_t id_len, void *ctx) {
	sse_ctx *state = (sse_ctx *)ctx;

	state->ids++;
	copy_text(state->id, sizeof(state->id), id, id_len);
}

static void test_basic(void) {
	tau_sse sse;
	tau_sse_callbacks callbacks = {on_event, on_comment, on_retry, on_id};
	sse_ctx ctx;
	tau_err err;
	const char *text = "event: delta\ndata: a\ndata: b\n\n";

	memset(&ctx, 0, sizeof(ctx));
	TAU_CHECK_INT_EQ(tau_sse_init(&sse, &callbacks, &ctx, 0, 0, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sse_feed(&sse, text, strlen(text), &err), TAU_OK);
	TAU_CHECK_INT_EQ(ctx.events, 1);
	TAU_CHECK_STR_EQ(ctx.event, "delta");
	TAU_CHECK_STR_EQ(ctx.data, "a\nb");
	TAU_CHECK_INT_EQ(ctx.data_len, 3);
	tau_sse_free(&sse);
}

static void test_fields(void) {
	tau_sse sse;
	tau_sse_callbacks callbacks = {on_event, on_comment, on_retry, on_id};
	sse_ctx ctx;
	tau_err err;
	const char *text = ": ping\nretry: 1500\nid: 7\ndata:\n\n";

	memset(&ctx, 0, sizeof(ctx));
	TAU_CHECK_INT_EQ(tau_sse_init(&sse, &callbacks, &ctx, 0, 0, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sse_feed(&sse, text, strlen(text), &err), TAU_OK);
	TAU_CHECK_INT_EQ(ctx.comments, 1);
	TAU_CHECK_STR_EQ(ctx.comment, " ping");
	TAU_CHECK_INT_EQ(ctx.retries, 1);
	TAU_CHECK_INT_EQ(ctx.retry_ms, 1500);
	TAU_CHECK_INT_EQ(ctx.ids, 1);
	TAU_CHECK_STR_EQ(ctx.id, "7");
	TAU_CHECK_INT_EQ(ctx.events, 1);
	TAU_CHECK_STR_EQ(ctx.event, "message");
	TAU_CHECK_INT_EQ(ctx.data_len, 0);
	tau_sse_free(&sse);
}

static void test_crlf_and_split(void) {
	tau_sse sse;
	tau_sse_callbacks callbacks = {on_event, on_comment, on_retry, on_id};
	sse_ctx ctx;
	tau_err err;
	const char *text = "data: one\r\n\r\ndata: two\r\n\r\n";
	size_t i;

	memset(&ctx, 0, sizeof(ctx));
	TAU_CHECK_INT_EQ(tau_sse_init(&sse, &callbacks, &ctx, 0, 0, &err), TAU_OK);
	for (i = 0; i < strlen(text); i++) {
		TAU_CHECK_INT_EQ(tau_sse_feed(&sse, text + i, 1, &err), TAU_OK);
	}
	TAU_CHECK_INT_EQ(tau_sse_end(&sse, &err), TAU_OK);
	TAU_CHECK_INT_EQ(ctx.events, 2);
	TAU_CHECK_STR_EQ(ctx.data, "two");
	tau_sse_free(&sse);
}

static void test_end_without_blank(void) {
	tau_sse sse;
	tau_sse_callbacks callbacks = {on_event, on_comment, on_retry, on_id};
	sse_ctx ctx;
	tau_err err;
	const char *text = "data: tail\n";

	memset(&ctx, 0, sizeof(ctx));
	TAU_CHECK_INT_EQ(tau_sse_init(&sse, &callbacks, &ctx, 0, 0, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sse_feed(&sse, text, strlen(text), &err), TAU_OK);
	TAU_CHECK_INT_EQ(ctx.events, 0);
	TAU_CHECK_INT_EQ(tau_sse_end(&sse, &err), TAU_OK);
	TAU_CHECK_INT_EQ(ctx.events, 1);
	TAU_CHECK_STR_EQ(ctx.data, "tail");
	tau_sse_free(&sse);
}

static void test_limits(void) {
	tau_sse sse;
	tau_sse_callbacks callbacks = {on_event, on_comment, on_retry, on_id};
	sse_ctx ctx;
	tau_err err;

	memset(&ctx, 0, sizeof(ctx));
	TAU_CHECK_INT_EQ(tau_sse_init(&sse, &callbacks, &ctx, 4, 0, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sse_feed(&sse, "data: 12345\n", 12, &err), TAU_ERR_PARSE);
	tau_sse_free(&sse);

	TAU_CHECK_INT_EQ(tau_sse_init(&sse, &callbacks, &ctx, 0, 4, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sse_feed(&sse, "data: abcd\n\n", 12, &err), TAU_ERR_PARSE);
	tau_sse_free(&sse);
}

static void test_invalid(void) {
	tau_err err;

	TAU_CHECK_INT_EQ(tau_sse_init(NULL, NULL, NULL, 0, 0, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_sse_feed(NULL, "x", 1, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_sse_end(NULL, &err), TAU_ERR_INVALID);
	tau_sse_free(NULL);
}

int main(void) {
	test_basic();
	test_fields();
	test_crlf_and_split();
	test_end_without_blank();
	test_limits();
	test_invalid();
	TAU_TEST_REPORT("test_sse");
}
