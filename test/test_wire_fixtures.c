#include "ai/anthropic.h"
#include "ai/openai.h"
#include "support/test_fixture.h"
#include "support/test_server.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	tau_ai_event_type types[32];
	size_t type_count;
	char text[128];
	size_t text_len;
	tau_ai_usage usage;
	tau_ai_stop_reason reason;
	char error[128];
} fixture_ctx;

static void record(const tau_ai_event *event, void *userdata) {
	fixture_ctx *ctx = (fixture_ctx *)userdata;

	if (ctx->type_count < sizeof(ctx->types) / sizeof(ctx->types[0])) {
		ctx->types[ctx->type_count++] = event->type;
	}
	if (event->type == TAU_AI_EVENT_TEXT_DELTA && event->delta != NULL) {
		if (ctx->text_len + event->delta_len < sizeof(ctx->text)) {
			memcpy(ctx->text + ctx->text_len, event->delta, event->delta_len);
			ctx->text_len += event->delta_len;
			ctx->text[ctx->text_len] = '\0';
		}
	}
	if ((event->type == TAU_AI_EVENT_DONE || event->type == TAU_AI_EVENT_ERROR) &&
		event->message != NULL) {
		ctx->usage = event->message->usage;
		ctx->reason = event->message->stop_reason;
		if (event->message->error_message != NULL) {
			(void)snprintf(ctx->error, sizeof(ctx->error), "%s", event->message->error_message);
		}
	}
}

static void init_message(tau_ai_message *message, tau_ai_role role, const char *text) {
	tau_ai_content *content;
	tau_err err;

	tau_ai_message_init(message, role, 0);
	content = tau_ai_message_add(message, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, text, strlen(text), &err), TAU_OK);
	}
}

static void make_url(char *buffer, size_t size, uint16_t port) {
	(void)snprintf(buffer, size, "http://127.0.0.1:%u", (unsigned)port);
}

static void test_anthropic_fixture(void) {
	tau_ai_message user;
	tau_ai_anthropic_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	fixture_ctx ctx;
	tau_err err;
	char base_url[128];
	char *fixture = NULL;
	size_t fixture_len = 0;

	memset(&response, 0, sizeof(response));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	TAU_CHECK_INT_EQ(tau_test_fixture_load("ai/anthropic_text.sse", &fixture, &fixture_len, &err),
					 TAU_OK);
	response.status = 200;
	response.content_type = "text/event-stream";
	response.body = fixture;
	response.body_len = fixture_len;
	response.chunked = true;
	response.chunk_size = 7;
	init_message(&user, TAU_AI_ROLE_USER, "fixture");
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "claude-fixture";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_anthropic_stream(&options, &err), TAU_OK);
	TAU_CHECK_STR_EQ(ctx.text, "fixture ok");
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_STOP);
	TAU_CHECK_INT_EQ(ctx.usage.input, 12);
	TAU_CHECK_INT_EQ(ctx.usage.output, 4);
	TAU_CHECK_INT_EQ(ctx.usage.cache_read, 2);
	TAU_CHECK_INT_EQ(ctx.usage.cache_write, 3);
	TAU_CHECK_INT_EQ(ctx.type_count, 6);
	TAU_CHECK_INT_EQ(ctx.types[0], TAU_AI_EVENT_START);
	TAU_CHECK_INT_EQ(ctx.types[1], TAU_AI_EVENT_TEXT_START);
	TAU_CHECK_INT_EQ(ctx.types[2], TAU_AI_EVENT_TEXT_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[3], TAU_AI_EVENT_TEXT_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[4], TAU_AI_EVENT_TEXT_END);
	TAU_CHECK_INT_EQ(ctx.types[5], TAU_AI_EVENT_DONE);
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 1);
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
	free(fixture);
}

static void test_openai_fixture(void) {
	tau_ai_message user;
	tau_ai_openai_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	fixture_ctx ctx;
	tau_err err;
	char base_url[128];
	char *fixture = NULL;
	size_t fixture_len = 0;

	memset(&response, 0, sizeof(response));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	TAU_CHECK_INT_EQ(tau_test_fixture_load("ai/openai_text.sse", &fixture, &fixture_len, &err),
					 TAU_OK);
	response.status = 200;
	response.content_type = "text/event-stream";
	response.body = fixture;
	response.body_len = fixture_len;
	response.chunked = true;
	response.chunk_size = 5;
	init_message(&user, TAU_AI_ROLE_USER, "fixture");
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-fixture";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_OK);
	TAU_CHECK_STR_EQ(ctx.text, "fixture ok");
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_STOP);
	TAU_CHECK_INT_EQ(ctx.usage.input, 10);
	TAU_CHECK_INT_EQ(ctx.usage.output, 2);
	TAU_CHECK_INT_EQ(ctx.usage.cache_read, 3);
	TAU_CHECK_INT_EQ(ctx.type_count, 6);
	TAU_CHECK_INT_EQ(ctx.types[0], TAU_AI_EVENT_START);
	TAU_CHECK_INT_EQ(ctx.types[1], TAU_AI_EVENT_TEXT_START);
	TAU_CHECK_INT_EQ(ctx.types[2], TAU_AI_EVENT_TEXT_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[3], TAU_AI_EVENT_TEXT_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[4], TAU_AI_EVENT_TEXT_END);
	TAU_CHECK_INT_EQ(ctx.types[5], TAU_AI_EVENT_DONE);
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 1);
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
	free(fixture);
}

int main(void) {
	test_anthropic_fixture();
	test_openai_fixture();
	TAU_TEST_REPORT("test_wire_fixtures");
}
