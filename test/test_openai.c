#include "ai/openai.h"
#include "support/test_server.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

typedef struct {
	tau_ai_event_type types[64];
	size_t type_count;
	char text[128];
	size_t text_len;
	char thinking[128];
	size_t thinking_len;
	char tool_arguments[128];
	size_t tool_len;
	char error[128];
	char response_id[64];
	char provider[32];
	char model[64];
	tau_ai_stop_reason reason;
	tau_ai_usage usage;
	size_t content_len;
	tau_ai_content_type done_types[8];
	size_t done_type_count;
	char done_tool_id[64];
	char done_tool_name[64];
	char done_tool_arguments[128];
	bool saw_tool;
	bool saw_thinking;
	bool abort_on_text;
	bool canceled;
} openai_ctx;

static void copy_str(char *dst, size_t cap, const char *src) {
	size_t len;

	if (src == NULL) {
		return;
	}
	len = strlen(src);
	if (len >= cap) {
		len = cap - 1;
	}
	memcpy(dst, src, len);
	dst[len] = '\0';
}

static void record(const tau_ai_event *event, void *userdata) {
	openai_ctx *ctx = (openai_ctx *)userdata;
	size_t i;

	if (ctx->type_count < sizeof(ctx->types) / sizeof(ctx->types[0])) {
		ctx->types[ctx->type_count++] = event->type;
	}
	if (event->type == TAU_AI_EVENT_TEXT_DELTA && ctx->abort_on_text) {
		ctx->canceled = true;
	}
	if (event->type == TAU_AI_EVENT_TEXT_START && event->text != NULL) {
		copy_str(ctx->text, sizeof(ctx->text), event->text);
		ctx->text_len = strlen(ctx->text);
	}
	if (event->type == TAU_AI_EVENT_TEXT_DELTA && event->delta != NULL) {
		if (ctx->text_len + event->delta_len < sizeof(ctx->text)) {
			memcpy(ctx->text + ctx->text_len, event->delta, event->delta_len);
			ctx->text_len += event->delta_len;
			ctx->text[ctx->text_len] = '\0';
		}
	}
	if (event->type == TAU_AI_EVENT_THINKING_DELTA && event->delta != NULL) {
		ctx->saw_thinking = true;
		if (ctx->thinking_len + event->delta_len < sizeof(ctx->thinking)) {
			memcpy(ctx->thinking + ctx->thinking_len, event->delta, event->delta_len);
			ctx->thinking_len += event->delta_len;
			ctx->thinking[ctx->thinking_len] = '\0';
		}
	}
	if (event->type == TAU_AI_EVENT_TOOLCALL_DELTA && event->delta != NULL) {
		ctx->saw_tool = true;
		if (ctx->tool_len + event->delta_len < sizeof(ctx->tool_arguments)) {
			memcpy(ctx->tool_arguments + ctx->tool_len, event->delta, event->delta_len);
			ctx->tool_len += event->delta_len;
			ctx->tool_arguments[ctx->tool_len] = '\0';
		}
	}
	if (event->type == TAU_AI_EVENT_DONE || event->type == TAU_AI_EVENT_ERROR) {
		ctx->reason = event->reason;
		if (event->message != NULL) {
			ctx->content_len = event->message->content_len;
			ctx->usage = event->message->usage;
			copy_str(ctx->response_id, sizeof(ctx->response_id), event->message->response_id);
			copy_str(ctx->provider, sizeof(ctx->provider), event->message->provider);
			copy_str(ctx->model, sizeof(ctx->model), event->message->model);
			if (event->message->error_message != NULL) {
				copy_str(ctx->error, sizeof(ctx->error), event->message->error_message);
			}
			ctx->done_type_count = event->message->content_len;
			if (ctx->done_type_count > sizeof(ctx->done_types) / sizeof(ctx->done_types[0])) {
				ctx->done_type_count = sizeof(ctx->done_types) / sizeof(ctx->done_types[0]);
			}
			for (i = 0; i < ctx->done_type_count; i++) {
				const tau_ai_content *content = &event->message->content[i];
				ctx->done_types[i] = content->type;
				if (content->type == TAU_AI_CONTENT_TOOL_CALL) {
					copy_str(ctx->done_tool_id, sizeof(ctx->done_tool_id), content->tool_call_id);
					copy_str(ctx->done_tool_name, sizeof(ctx->done_tool_name), content->tool_name);
					copy_str(ctx->done_tool_arguments, sizeof(ctx->done_tool_arguments),
							 content->arguments_json);
				}
			}
		}
	}
	if (event->type == TAU_AI_EVENT_ERROR && event->error != NULL) {
		copy_str(ctx->error, sizeof(ctx->error), event->error->message);
	}
}

static bool should_cancel(void *userdata) {
	return ((openai_ctx *)userdata)->canceled;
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

static void test_text_stream(void) {
	static const char sse[] =
		"data: {\"id\":\"chatcmpl-1\",\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\",\"content\":\"\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-1\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"Hello\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-1\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\" world\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-1\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}],\"usage\":{\"prompt_tokens\":10,\"completion_tokens\":2,\"prompt_tokens_details\":{\"cached_tokens\":3}}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	openai_ctx ctx;
	tau_err err;
	char base_url[128];
	const char *request_body;

	memset(&response, 0, sizeof(response));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	response.status = 200;
	response.content_type = "text/event-stream";
	response.body = sse;
	response.body_len = strlen(sse);
	response.chunked = true;
	response.chunk_size = 1;
	init_message(&user, TAU_AI_ROLE_USER, "Say hi");
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-test";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.system_prompt = "Be concise";
	options.messages = &user;
	options.message_len = 1;
	options.max_tokens = 64;
	options.thinking_level = "max";
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_OK);
	TAU_CHECK_INT_EQ(ctx.type_count, 6);
	TAU_CHECK_INT_EQ(ctx.types[0], TAU_AI_EVENT_START);
	TAU_CHECK_INT_EQ(ctx.types[1], TAU_AI_EVENT_TEXT_START);
	TAU_CHECK_INT_EQ(ctx.types[2], TAU_AI_EVENT_TEXT_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[3], TAU_AI_EVENT_TEXT_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[4], TAU_AI_EVENT_TEXT_END);
	TAU_CHECK_INT_EQ(ctx.types[5], TAU_AI_EVENT_DONE);
	TAU_CHECK_STR_EQ(ctx.text, "Hello world");
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_STOP);
	TAU_CHECK_STR_EQ(ctx.response_id, "chatcmpl-1");
	TAU_CHECK_STR_EQ(ctx.provider, "openai");
	TAU_CHECK_STR_EQ(ctx.model, "gpt-test");
	TAU_CHECK_INT_EQ(ctx.usage.input, 10);
	TAU_CHECK_INT_EQ(ctx.usage.output, 2);
	TAU_CHECK_INT_EQ(ctx.usage.cache_read, 3);
	TAU_CHECK_INT_EQ(ctx.content_len, 1);
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 1);
	TAU_CHECK_STR_EQ(tau_test_server_last_method(server), "POST");
	TAU_CHECK_STR_EQ(tau_test_server_last_path(server), "/chat/completions");
	request_body = tau_test_server_last_body(server);
	TAU_CHECK(strstr(request_body, "\"model\":\"gpt-test\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"stream\":true") != NULL);
	TAU_CHECK(strstr(request_body, "\"content\":\"Be concise\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"content\":\"Say hi\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"max_tokens\":64") != NULL);
	TAU_CHECK(strstr(request_body, "\"reasoning_effort\":\"high\"") != NULL);
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_reasoning_tool_stream(void) {
	static const char sse[] =
		"data: {\"id\":\"chatcmpl-2\",\"choices\":[{\"index\":0,\"delta\":{\"reasoning_content\":\"think\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-2\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"Hi\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-2\",\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_1\",\"type\":\"function\",\"function\":{\"name\":\"read_file\",\"arguments\":\"{\\\"path\\\":\"}}]},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-2\",\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"\\\"x\\\"}\"}}]},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-2\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}],\"usage\":{\"prompt_tokens\":5,\"completion_tokens\":9}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	openai_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&response, 0, sizeof(response));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	response.status = 200;
	response.content_type = "text/event-stream";
	response.body = sse;
	response.body_len = strlen(sse);
	response.chunked = true;
	response.chunk_size = 2;
	init_message(&user, TAU_AI_ROLE_USER, "Use a tool");
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-test";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_OK);
	TAU_CHECK_STR_EQ(ctx.thinking, "think");
	TAU_CHECK_STR_EQ(ctx.text, "Hi");
	TAU_CHECK_STR_EQ(ctx.tool_arguments, "{\"path\":\"x\"}");
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_TOOL_USE);
	TAU_CHECK_INT_EQ(ctx.done_type_count, 3);
	TAU_CHECK_INT_EQ(ctx.done_types[0], TAU_AI_CONTENT_THINKING);
	TAU_CHECK_INT_EQ(ctx.done_types[1], TAU_AI_CONTENT_TEXT);
	TAU_CHECK_INT_EQ(ctx.done_types[2], TAU_AI_CONTENT_TOOL_CALL);
	TAU_CHECK_STR_EQ(ctx.done_tool_id, "call_1");
	TAU_CHECK_STR_EQ(ctx.done_tool_name, "read_file");
	TAU_CHECK_STR_EQ(ctx.done_tool_arguments, "{\"path\":\"x\"}");
	TAU_CHECK_INT_EQ(ctx.usage.input, 5);
	TAU_CHECK_INT_EQ(ctx.usage.output, 9);
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_http_error(void) {
	static const char body[] =
		"{\"error\":{\"type\":\"invalid_request_error\",\"message\":\"bad key\"}}";
	tau_ai_message user;
	tau_ai_openai_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	openai_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&response, 0, sizeof(response));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	response.status = 401;
	response.content_type = "application/json";
	response.body = body;
	response.body_len = strlen(body);
	init_message(&user, TAU_AI_ROLE_USER, "hello");
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-test";
	options.api_key = "bad";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_ERR_PROVIDER);
	TAU_CHECK_INT_EQ(ctx.type_count, 1);
	TAU_CHECK_INT_EQ(ctx.types[0], TAU_AI_EVENT_ERROR);
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_ERROR);
	TAU_CHECK_STR_EQ(ctx.error, "bad key");
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_retry_success(void) {
	static const char error_body[] =
		"{\"error\":{\"type\":\"server_error\",\"message\":\"busy\"}}";
	static const char sse[] =
		"data: {\"id\":\"chatcmpl-retry\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"retried\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-retry\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_options options;
	tau_test_response responses[2];
	tau_test_server *server = NULL;
	openai_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&responses, 0, sizeof(responses));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	responses[0].status = 429;
	responses[0].content_type = "application/json";
	responses[0].body = error_body;
	responses[0].body_len = strlen(error_body);
	responses[0].headers = "Retry-After-MS: 0\r\n";
	responses[1].status = 200;
	responses[1].content_type = "text/event-stream";
	responses[1].body = sse;
	responses[1].body_len = strlen(sse);
	init_message(&user, TAU_AI_ROLE_USER, "retry");
	TAU_CHECK_INT_EQ(tau_test_server_start_sequence(&server, responses, 2, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-test";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	options.max_retries = 1;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_OK);
	TAU_CHECK_STR_EQ(ctx.text, "retried");
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_STOP);
	TAU_CHECK_INT_EQ(ctx.type_count, 5);
	TAU_CHECK_INT_EQ(ctx.types[0], TAU_AI_EVENT_START);
	TAU_CHECK_INT_EQ(ctx.types[4], TAU_AI_EVENT_DONE);
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 2);
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_retry_not_allowed(void) {
	static const char error_body[] =
		"{\"error\":{\"type\":\"rate_limit_error\",\"message\":\"busy\"}}";
	tau_ai_message user;
	tau_ai_openai_options options;
	tau_test_response responses[2];
	tau_test_server *server = NULL;
	openai_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&responses, 0, sizeof(responses));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	responses[0].status = 429;
	responses[0].content_type = "application/json";
	responses[0].body = error_body;
	responses[0].body_len = strlen(error_body);
	responses[0].headers = "X-Should-Retry: false\r\n";
	responses[1] = responses[0];
	init_message(&user, TAU_AI_ROLE_USER, "retry");
	TAU_CHECK_INT_EQ(tau_test_server_start_sequence(&server, responses, 2, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-test";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	options.max_retries = 2;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_ERR_PROVIDER);
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 1);
	TAU_CHECK_STR_EQ(ctx.error, "busy");
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_retry_exhausted(void) {
	static const char error_body[] =
		"{\"error\":{\"type\":\"server_error\",\"message\":\"busy\"}}";
	tau_ai_message user;
	tau_ai_openai_options options;
	tau_test_response responses[2];
	tau_test_server *server = NULL;
	openai_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&responses, 0, sizeof(responses));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	responses[0].status = 503;
	responses[0].content_type = "application/json";
	responses[0].body = error_body;
	responses[0].body_len = strlen(error_body);
	responses[0].headers = "Retry-After-MS: 0\r\n";
	responses[1] = responses[0];
	init_message(&user, TAU_AI_ROLE_USER, "retry");
	TAU_CHECK_INT_EQ(tau_test_server_start_sequence(&server, responses, 2, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-test";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	options.max_retries = 1;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_ERR_PROVIDER);
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 2);
	TAU_CHECK_STR_EQ(ctx.error, "busy");
	TAU_CHECK_INT_EQ(ctx.type_count, 1);
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_retry_delay_cap(void) {
	static const char error_body[] =
		"{\"error\":{\"type\":\"rate_limit_error\",\"message\":\"busy\"}}";
	tau_ai_message user;
	tau_ai_openai_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	openai_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&response, 0, sizeof(response));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	response.status = 429;
	response.content_type = "application/json";
	response.body = error_body;
	response.body_len = strlen(error_body);
	response.headers = "Retry-After: 1000\r\n";
	init_message(&user, TAU_AI_ROLE_USER, "retry");
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-test";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	options.max_retries = 2;
	options.max_retry_delay_ms = 1000;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_ERR_PROVIDER);
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 1);
	TAU_CHECK(strstr(err.message, "Server requested 1000s retry delay (max: 1s)") != NULL);
	TAU_CHECK(strstr(err.message, "busy") != NULL);
	TAU_CHECK_STR_EQ(ctx.error, "busy");
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}


static void test_aborted_assistant_skipped(void) {
	static const char sse[] =
		"data: {\"id\":\"chatcmpl-skip\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"ok\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-skip\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message messages[3];
	tau_ai_content *content;
	tau_ai_openai_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	openai_ctx ctx;
	tau_err err;
	char base_url[128];
	const char *request_body;

	memset(&response, 0, sizeof(response));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	response.status = 200;
	response.content_type = "text/event-stream";
	response.body = sse;
	response.body_len = strlen(sse);
	init_message(&messages[0], TAU_AI_ROLE_USER, "first");
	tau_ai_message_init(&messages[1], TAU_AI_ROLE_ASSISTANT, 0);
	messages[1].stop_reason = TAU_AI_STOP_ABORTED;
	content = tau_ai_message_add(&messages[1], TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "partial", 7, &err), TAU_OK);
	}
	content = tau_ai_message_add(&messages[1], TAU_AI_CONTENT_TOOL_CALL, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_tool_call(content, "call_x", "read_file", "{}", &err),
						 TAU_OK);
	}
	init_message(&messages[2], TAU_AI_ROLE_USER, "again");
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-test";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = messages;
	options.message_len = 3;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_OK);
	request_body = tau_test_server_last_body(server);
	TAU_CHECK(strstr(request_body, "partial") == NULL);
	TAU_CHECK(strstr(request_body, "call_x") == NULL);
	TAU_CHECK(strstr(request_body, "again") != NULL);
	tau_ai_message_free(&messages[0]);
	tau_ai_message_free(&messages[1]);
	tau_ai_message_free(&messages[2]);
	tau_test_server_stop(server);
}


static void test_keyless_no_auth(void) {
	static const char sse[] =
		"data: {\"id\":\"chatcmpl-keyless\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"local\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-keyless\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	openai_ctx ctx;
	tau_err err;
	char base_url[128];
	const char *headers;
	const char *body;

	memset(&response, 0, sizeof(response));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	response.status = 200;
	response.content_type = "text/event-stream";
	response.body = sse;
	response.body_len = strlen(sse);
	init_message(&user, TAU_AI_ROLE_USER, "hi");
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "local-model";
	options.api_key = "";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_OK);
	TAU_CHECK_STR_EQ(ctx.text, "local");
	headers = tau_test_server_last_headers(server);
	TAU_CHECK(headers != NULL);
	if (headers != NULL) {
		TAU_CHECK(strstr(headers, "Authorization") == NULL);
	}
	body = tau_test_server_last_body(server);
	TAU_CHECK(strstr(body, "stream_options") == NULL);
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_invalid(void) {
	tau_ai_openai_options options;
	tau_err err;

	memset(&options, 0, sizeof(options));
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(NULL, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_ERR_INVALID);
	options.model = "m";
	options.api_key = "k";
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_ERR_INVALID);
	options.on_event = record;
	options.message_len = 1;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_ERR_INVALID);
}


static void test_request_shapes(void) {
	static const tau_ai_tool tools[] = {
		{"read_file", "Read a file",
		 "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},"
		 "\"required\":[\"path\"]}"},
	};
	static const char sse[] =
		"data: {\"id\":\"chatcmpl-3\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"ok\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-3\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
		"data: [DONE]\n\n";
	static const unsigned char image[] = {0x01, 0x02, 0x03};
	tau_ai_message messages[3];
	tau_ai_content *content;
	tau_ai_openai_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	openai_ctx ctx;
	tau_err err;
	char base_url[128];
	const char *request_body;

	memset(&response, 0, sizeof(response));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	response.status = 200;
	response.content_type = "text/event-stream";
	response.body = sse;
	response.body_len = strlen(sse);
	init_message(&messages[0], TAU_AI_ROLE_USER, "hello");
	content = tau_ai_message_add(&messages[0], TAU_AI_CONTENT_IMAGE, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_image(content, "image/png", image, sizeof(image), &err),
						 TAU_OK);
	}
	tau_ai_message_init(&messages[1], TAU_AI_ROLE_ASSISTANT, 0);
	content = tau_ai_message_add(&messages[1], TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "calling", 7, &err), TAU_OK);
	}
	content = tau_ai_message_add(&messages[1], TAU_AI_CONTENT_TOOL_CALL, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_tool_call(content, "call_1", "read_file",
													   "{\"path\":\"x\"}", &err),
						 TAU_OK);
	}
	tau_ai_message_init(&messages[2], TAU_AI_ROLE_TOOL_RESULT, 0);
	content = tau_ai_message_add(&messages[2], TAU_AI_CONTENT_TOOL_RESULT, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_tool_result(content, "call_1", "read_file", "ok", 2,
														 false, &err),
						 TAU_OK);
	}
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-test";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = messages;
	options.message_len = 3;
	options.tools = tools;
	options.tool_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_OK);
	request_body = tau_test_server_last_body(server);
	TAU_CHECK(strstr(request_body, "\"role\":\"user\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"type\":\"image_url\"") != NULL);
	TAU_CHECK(strstr(request_body, "data:image/png;base64,AQID") != NULL);
	TAU_CHECK(strstr(request_body, "\"role\":\"assistant\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"tool_calls\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"id\":\"call_1\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"name\":\"read_file\"") != NULL);
	TAU_CHECK(strstr(request_body, "{\\\"path\\\":\\\"x\\\"}") != NULL);
	TAU_CHECK(strstr(request_body, "\"role\":\"tool\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"tool_call_id\":\"call_1\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"content\":\"ok\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"tools\":[{\"type\":\"function\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"function\":{\"name\":\"read_file\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"description\":\"Read a file\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"parameters\":{\"type\":\"object\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"required\":[\"path\"]") != NULL);
	tau_ai_message_free(&messages[0]);
	tau_ai_message_free(&messages[1]);
	tau_ai_message_free(&messages[2]);
	tau_test_server_stop(server);
}

static void test_structured_tool_result_request(void) {
	static const char sse[] =
		"data: {\"id\":\"chatcmpl-parts\",\"choices\":[{\"index\":0,\"delta\":"
		"{\"content\":\"ok\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-parts\",\"choices\":[{\"index\":0,\"delta\":{},"
		"\"finish_reason\":\"stop\"}]}\n\n"
		"data: [DONE]\n\n";
	static const unsigned char image[] = {0x01, 0x02, 0x03};
	tau_ai_message messages[3];
	tau_ai_content *content;
	tau_ai_content *part;
	tau_ai_openai_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	openai_ctx ctx;
	tau_err err;
	char base_url[128];
	const char *request_body;

	memset(&response, 0, sizeof(response));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	response.status = 200;
	response.content_type = "text/event-stream";
	response.body = sse;
	response.body_len = strlen(sse);
	init_message(&messages[0], TAU_AI_ROLE_USER, "go");
	tau_ai_message_init(&messages[1], TAU_AI_ROLE_ASSISTANT, 0);
	content = tau_ai_message_add(&messages[1], TAU_AI_CONTENT_TOOL_CALL, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_tool_call(content, "call_1", "image_tool",
												  "{}", &err),
					 TAU_OK);
	tau_ai_message_init(&messages[2], TAU_AI_ROLE_TOOL_RESULT, 0);
	content = tau_ai_message_add(&messages[2], TAU_AI_CONTENT_TOOL_RESULT, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_tool_result(content, "call_1", "image_tool", "", 0,
													 false, &err),
					 TAU_OK);
	part = tau_ai_content_add_part(content, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(part != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(part, "caption", 7, &err), TAU_OK);
	part = tau_ai_content_add_part(content, TAU_AI_CONTENT_IMAGE, &err);
	TAU_CHECK(part != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_image(part, "image/png", image, sizeof(image), &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-test";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = messages;
	options.message_len = 3;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_OK);
	request_body = tau_test_server_last_body(server);
	TAU_CHECK(strstr(request_body, "\"role\":\"tool\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"tool_call_id\":\"call_1\"") != NULL);
	TAU_CHECK(strstr(request_body,
					 "\"content\":[{\"type\":\"text\",\"text\":\"caption\"},"
					 "{\"type\":\"image_url\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"url\":\"data:image/png;base64,AQID\"") != NULL);
	tau_ai_message_free(&messages[0]);
	tau_ai_message_free(&messages[1]);
	tau_ai_message_free(&messages[2]);
	tau_test_server_stop(server);
}

static void test_cancel_stream(void) {
	static const char sse[] =
		"data: {\"id\":\"chatcmpl-cancel\",\"choices\":[{\"index\":0,\"delta\":"
		"{\"role\":\"assistant\",\"content\":\"\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-cancel\",\"choices\":[{\"index\":0,\"delta\":"
		"{\"content\":\"first\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-cancel\",\"choices\":[{\"index\":0,\"delta\":"
		"{\"content\":\"second\"},\"finish_reason\":null}]}\n\n"
		"data: {\"id\":\"chatcmpl-cancel\",\"choices\":[{\"index\":0,\"delta\":{},"
		"\"finish_reason\":\"stop\"}]}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	openai_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&response, 0, sizeof(response));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	response.status = 200;
	response.content_type = "text/event-stream";
	response.body = sse;
	response.body_len = strlen(sse);
	response.chunked = true;
	response.chunk_size = 1;
	ctx.abort_on_text = true;
	init_message(&user, TAU_AI_ROLE_USER, "Cancel this");
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-test";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	options.max_retries = 3;
	options.should_abort = should_cancel;
	options.abort_ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_stream(&options, &err), TAU_ERR_CANCELED);
	TAU_CHECK(ctx.canceled);
	TAU_CHECK_STR_EQ(ctx.text, "first");
	TAU_CHECK(ctx.type_count >= 4);
	TAU_CHECK_INT_EQ(ctx.types[ctx.type_count - 1], TAU_AI_EVENT_ERROR);
	TAU_CHECK_STR_EQ(ctx.error, "Operation aborted");
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 1);
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

int main(void) {
	test_text_stream();
	test_reasoning_tool_stream();
	test_structured_tool_result_request();
	test_cancel_stream();
	test_request_shapes();
	test_http_error();
	test_retry_success();
	test_retry_not_allowed();
	test_retry_exhausted();
	test_retry_delay_cap();
	test_invalid();
	test_aborted_assistant_skipped();
	test_keyless_no_auth();
	TAU_TEST_REPORT("test_openai");
}
