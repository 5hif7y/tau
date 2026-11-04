#include "ai/provider.h"
#include "support/test_server.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

typedef struct {
	char text[128];
	size_t text_len;
	size_t event_count;
	tau_ai_stop_reason reason;
} provider_ctx;

static void record(const tau_ai_event *event, void *userdata) {
	provider_ctx *ctx = (provider_ctx *)userdata;

	ctx->event_count++;
	if (event->type == TAU_AI_EVENT_TEXT_START) {
		ctx->text[0] = '\0';
		ctx->text_len = 0;
	}
	if (event->type == TAU_AI_EVENT_TEXT_DELTA && event->delta != NULL) {
		if (ctx->text_len + event->delta_len < sizeof(ctx->text)) {
			memcpy(ctx->text + ctx->text_len, event->delta, event->delta_len);
			ctx->text_len += event->delta_len;
			ctx->text[ctx->text_len] = '\0';
		}
	}
	if (event->type == TAU_AI_EVENT_DONE || event->type == TAU_AI_EVENT_ERROR) {
		ctx->reason = event->reason;
	}
}

static void init_message(tau_ai_message *message, const char *text) {
	tau_ai_content *content;
	tau_err err;

	tau_ai_message_init(message, TAU_AI_ROLE_USER, 0);
	content = tau_ai_message_add(message, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, text, strlen(text), &err), TAU_OK);
	}
}

static void make_url(char *buffer, size_t size, uint16_t port) {
	(void)snprintf(buffer, size, "http://127.0.0.1:%u", (unsigned)port);
}

static void test_lookup(void) {
	const tau_ai_provider *provider;

	TAU_CHECK(tau_ai_provider_find("anthropic-messages") != NULL);
	TAU_CHECK(tau_ai_provider_find("openai-completions") != NULL);
	TAU_CHECK(tau_ai_provider_find("openai-responses") != NULL);
	TAU_CHECK(tau_ai_provider_find("unknown") == NULL);
	TAU_CHECK(tau_ai_provider_find(NULL) == NULL);
	provider = tau_ai_provider_find("openai-completions");
	TAU_CHECK_STR_EQ(provider->api, "openai-completions");
	TAU_CHECK(provider->stream != NULL);
	provider = tau_ai_provider_find("openai-responses");
	TAU_CHECK_STR_EQ(provider->api, "openai-responses");
	TAU_CHECK(provider->stream != NULL);
}

static void test_invalid(void) {
	tau_ai_provider invalid;
	tau_ai_request request;
	tau_err err;

	memset(&invalid, 0, sizeof(invalid));
	memset(&request, 0, sizeof(request));
	TAU_CHECK_INT_EQ(tau_ai_provider_stream(NULL, &request, NULL, record, NULL, &err),
					 TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_provider_stream(&invalid, &request, NULL, record, NULL, &err),
					 TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_provider_stream(tau_ai_provider_find("openai-completions"), NULL,
											 NULL, record, NULL, &err),
					 TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_provider_stream(tau_ai_provider_find("openai-completions"), &request,
											 NULL, NULL, NULL, &err),
					 TAU_ERR_INVALID);
}

static void test_faux(void) {
	tau_ai_faux faux;
	tau_ai_provider provider;
	tau_ai_request request;
	provider_ctx ctx;
	tau_err err;

	memset(&request, 0, sizeof(request));
	memset(&ctx, 0, sizeof(ctx));
	tau_ai_faux_init(&faux);
	TAU_CHECK_INT_EQ(tau_ai_faux_set_text(&faux, "faux hello", 10, &err), TAU_OK);
	provider = tau_ai_provider_faux(&faux);
	request.model = "faux-model";
	TAU_CHECK_STR_EQ(provider.api, "faux");
	TAU_CHECK_INT_EQ(tau_ai_provider_stream(&provider, &request, NULL, record, &ctx, &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(ctx.text, "faux hello");
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_STOP);
	TAU_CHECK(ctx.event_count >= 5);
	tau_ai_faux_free(&faux);
}

static void test_openai_dispatch(void) {
	static const char sse[] =
		"data: {\"id\":\"chatcmpl-1\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"ok\"},"
		"\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-1\",\"choices\":[{\"index\":0,\"delta\":{},"
		"\"finish_reason\":\"stop\"}]}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_request request;
	tau_test_response response;
	tau_test_server *server = NULL;
	provider_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&response, 0, sizeof(response));
	memset(&request, 0, sizeof(request));
	memset(&ctx, 0, sizeof(ctx));
	response.status = 200;
	response.content_type = "text/event-stream";
	response.body = sse;
	response.body_len = strlen(sse);
	init_message(&user, "hello");
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	request.model = "gpt-test";
	request.api_key = "test-key";
	request.messages = &user;
	request.message_len = 1;
	TAU_CHECK_INT_EQ(tau_ai_provider_stream(tau_ai_provider_find("openai-completions"), &request,
											base_url, record, &ctx, &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(ctx.text, "ok");
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_STOP);
	TAU_CHECK_STR_EQ(tau_test_server_last_path(server), "/chat/completions");
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_anthropic_dispatch(void) {
	static const char sse[] =
		"event: message_start\n"
		"data: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\",\"usage\":"
		"{\"input_tokens\":1,\"output_tokens\":0}}}\n\n"
		"event: content_block_start\n"
		"data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":"
		"{\"type\":\"text\",\"text\":\"\"}}\n\n"
		"event: content_block_delta\n"
		"data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":"
		"{\"type\":\"text_delta\",\"text\":\"ok\"}}\n\n"
		"event: content_block_stop\n"
		"data: {\"type\":\"content_block_stop\",\"index\":0}\n\n"
		"event: message_delta\n"
		"data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"},"
		"\"usage\":{\"output_tokens\":1}}\n\n"
		"event: message_stop\n"
		"data: {\"type\":\"message_stop\"}\n\n";
	tau_ai_message user;
	tau_ai_request request;
	tau_test_response response;
	tau_test_server *server = NULL;
	provider_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&response, 0, sizeof(response));
	memset(&request, 0, sizeof(request));
	memset(&ctx, 0, sizeof(ctx));
	response.status = 200;
	response.content_type = "text/event-stream";
	response.body = sse;
	response.body_len = strlen(sse);
	init_message(&user, "hello");
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	request.model = "claude-test";
	request.api_key = "test-key";
	request.messages = &user;
	request.message_len = 1;
	TAU_CHECK_INT_EQ(tau_ai_provider_stream(tau_ai_provider_find("anthropic-messages"), &request,
											base_url, record, &ctx, &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(ctx.text, "ok");
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_STOP);
	TAU_CHECK_STR_EQ(tau_test_server_last_path(server), "/v1/messages");
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

int main(void) {
	test_lookup();
	test_invalid();
	test_faux();
	test_openai_dispatch();
	test_anthropic_dispatch();
	TAU_TEST_REPORT("test_provider");
}
