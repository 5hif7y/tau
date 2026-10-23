#include "ai/faux.h"
#include "test.h"

#include <string.h>

typedef struct {
	tau_ai_event_type types[64];
	size_t type_count;
	char text[128];
	size_t text_len;
	char tool_arguments[128];
	size_t tool_len;
	tau_ai_stop_reason reason;
	char error[128];
	char done_provider[32];
	char done_model[64];
	char done_text[128];
	char done_tool_id[64];
	char done_tool_name[64];
	char done_error[128];
	tau_ai_content_type done_content_type;
	size_t done_content_len;
	tau_ai_stop_reason done_stop_reason;
	bool saw_partial;
} faux_ctx;

static void record(const tau_ai_event *event, void *userdata) {
	faux_ctx *ctx = (faux_ctx *)userdata;

	if (ctx->type_count < sizeof(ctx->types) / sizeof(ctx->types[0])) {
		ctx->types[ctx->type_count++] = event->type;
	}
	if (event->partial != NULL) {
		ctx->saw_partial = true;
	}
	if (event->type == TAU_AI_EVENT_TEXT_DELTA && event->delta != NULL) {
		if (ctx->text_len + event->delta_len < sizeof(ctx->text)) {
			memcpy(ctx->text + ctx->text_len, event->delta, event->delta_len);
			ctx->text_len += event->delta_len;
			ctx->text[ctx->text_len] = '\0';
		}
	}
	if (event->type == TAU_AI_EVENT_TOOLCALL_DELTA && event->delta != NULL) {
		if (ctx->tool_len + event->delta_len < sizeof(ctx->tool_arguments)) {
			memcpy(ctx->tool_arguments + ctx->tool_len, event->delta, event->delta_len);
			ctx->tool_len += event->delta_len;
			ctx->tool_arguments[ctx->tool_len] = '\0';
		}
	}
	if (event->type == TAU_AI_EVENT_DONE || event->type == TAU_AI_EVENT_ERROR) {
		ctx->reason = event->reason;
		ctx->done_stop_reason = event->reason;
		if (event->message != NULL) {
			if (event->message->provider != NULL) {
				snprintf(ctx->done_provider, sizeof(ctx->done_provider), "%s", event->message->provider);
			}
			if (event->message->model != NULL) {
				snprintf(ctx->done_model, sizeof(ctx->done_model), "%s", event->message->model);
			}
			if (event->message->error_message != NULL) {
				snprintf(ctx->done_error, sizeof(ctx->done_error), "%s", event->message->error_message);
			}
			ctx->done_content_len = event->message->content_len;
			if (event->message->content_len != 0) {
				const tau_ai_content *content = &event->message->content[0];
				ctx->done_content_type = content->type;
				if (content->text != NULL) {
					snprintf(ctx->done_text, sizeof(ctx->done_text), "%s", content->text);
				}
				if (content->tool_call_id != NULL) {
					snprintf(ctx->done_tool_id, sizeof(ctx->done_tool_id), "%s",
							 content->tool_call_id);
				}
				if (content->tool_name != NULL) {
					snprintf(ctx->done_tool_name, sizeof(ctx->done_tool_name), "%s",
							 content->tool_name);
				}
			}
		}
	}
	if (event->type == TAU_AI_EVENT_ERROR && event->error != NULL) {
		size_t len = strlen(event->error->message);
		if (len >= sizeof(ctx->error)) {
			len = sizeof(ctx->error) - 1;
		}
		memcpy(ctx->error, event->error->message, len);
		ctx->error[len] = '\0';
	}
}

static void test_text(void) {
	tau_ai_faux faux;
	tau_ai_request request;
	faux_ctx ctx;
	tau_err err;

	memset(&request, 0, sizeof(request));
	memset(&ctx, 0, sizeof(ctx));
	request.model = "faux-test";
	tau_ai_faux_init(&faux);
	TAU_CHECK_INT_EQ(faux.chunk_size, 16);
	TAU_CHECK_INT_EQ(tau_ai_faux_set_text(&faux, "hello world", 11, &err), TAU_OK);
	faux.chunk_size = 4;
	TAU_CHECK_INT_EQ(tau_ai_faux_stream(&faux, &request, record, &ctx, &err), TAU_OK);
	TAU_CHECK_STR_EQ(ctx.text, "hello world");
	TAU_CHECK_INT_EQ(ctx.type_count, 7);
	TAU_CHECK_INT_EQ(ctx.types[0], TAU_AI_EVENT_START);
	TAU_CHECK_INT_EQ(ctx.types[1], TAU_AI_EVENT_TEXT_START);
	TAU_CHECK_INT_EQ(ctx.types[2], TAU_AI_EVENT_TEXT_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[3], TAU_AI_EVENT_TEXT_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[4], TAU_AI_EVENT_TEXT_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[5], TAU_AI_EVENT_TEXT_END);
	TAU_CHECK_INT_EQ(ctx.types[6], TAU_AI_EVENT_DONE);
	TAU_CHECK(ctx.saw_partial);
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_STOP);
	TAU_CHECK_STR_EQ(ctx.done_provider, "faux");
	TAU_CHECK_STR_EQ(ctx.done_model, "faux-test");
	TAU_CHECK_INT_EQ(ctx.done_content_len, 1);
	TAU_CHECK_INT_EQ(ctx.done_content_type, TAU_AI_CONTENT_TEXT);
	TAU_CHECK_STR_EQ(ctx.done_text, "hello world");
	tau_ai_faux_free(&faux);
}

static void test_tool(void) {
	tau_ai_faux faux;
	faux_ctx ctx;
	tau_err err;

	memset(&ctx, 0, sizeof(ctx));
	tau_ai_faux_init(&faux);
	TAU_CHECK_INT_EQ(tau_ai_faux_set_tool_call(&faux, "call-1", "read_file", "{\"path\":\"x\"}",
											   &err),
					 TAU_OK);
	faux.chunk_size = 4;
	TAU_CHECK_INT_EQ(tau_ai_faux_stream(&faux, NULL, record, &ctx, &err), TAU_OK);
	TAU_CHECK_STR_EQ(ctx.tool_arguments, "{\"path\":\"x\"}");
	TAU_CHECK_INT_EQ(ctx.type_count, 7);
	TAU_CHECK_INT_EQ(ctx.types[0], TAU_AI_EVENT_START);
	TAU_CHECK_INT_EQ(ctx.types[1], TAU_AI_EVENT_TOOLCALL_START);
	TAU_CHECK_INT_EQ(ctx.types[2], TAU_AI_EVENT_TOOLCALL_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[3], TAU_AI_EVENT_TOOLCALL_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[4], TAU_AI_EVENT_TOOLCALL_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[5], TAU_AI_EVENT_TOOLCALL_END);
	TAU_CHECK_INT_EQ(ctx.types[6], TAU_AI_EVENT_DONE);
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_TOOL_USE);
	TAU_CHECK_STR_EQ(ctx.done_model, "faux");
	TAU_CHECK_INT_EQ(ctx.done_content_len, 1);
	TAU_CHECK_INT_EQ(ctx.done_content_type, TAU_AI_CONTENT_TOOL_CALL);
	TAU_CHECK_STR_EQ(ctx.done_tool_id, "call-1");
	TAU_CHECK_STR_EQ(ctx.done_tool_name, "read_file");
	tau_ai_faux_free(&faux);
}

static void test_error(void) {
	tau_ai_faux faux;
	faux_ctx ctx;
	tau_err err;

	memset(&ctx, 0, sizeof(ctx));
	tau_ai_faux_init(&faux);
	TAU_CHECK_INT_EQ(tau_ai_faux_set_error(&faux, "boom", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_ai_faux_stream(&faux, NULL, record, &ctx, &err), TAU_OK);
	TAU_CHECK_INT_EQ(ctx.type_count, 2);
	TAU_CHECK_INT_EQ(ctx.types[0], TAU_AI_EVENT_START);
	TAU_CHECK_INT_EQ(ctx.types[1], TAU_AI_EVENT_ERROR);
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_ERROR);
	TAU_CHECK_STR_EQ(ctx.error, "boom");
	TAU_CHECK_STR_EQ(ctx.done_error, "boom");
	TAU_CHECK_INT_EQ(ctx.done_stop_reason, TAU_AI_STOP_ERROR);
	tau_ai_faux_free(&faux);
}

static void test_invalid(void) {
	tau_ai_faux faux;
	tau_err err;

	tau_ai_faux_init(&faux);
	TAU_CHECK_INT_EQ(tau_ai_faux_stream(NULL, NULL, record, NULL, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_faux_stream(&faux, NULL, NULL, NULL, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_faux_set_text(NULL, "x", 1, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_faux_set_error(NULL, "x", &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_faux_set_tool_call(&faux, NULL, "x", "{}", &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_faux_set_text(&faux, NULL, 1, &err), TAU_ERR_INVALID);
	tau_ai_faux_free(&faux);
}

int main(void) {
	test_text();
	test_tool();
	test_error();
	test_invalid();
	TAU_TEST_REPORT("test_faux");
}
