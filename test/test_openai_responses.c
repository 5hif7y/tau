#include "ai/openai_responses.h"
#include "support/test_server.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

typedef struct {
	tau_ai_event_type types[64];
	size_t type_count;
	char text[256];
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
	bool capture_assistant;
	bool has_assistant;
	tau_ai_message assistant;
} responses_ctx;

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
	responses_ctx *ctx = (responses_ctx *)userdata;
	size_t i;

	if (ctx->type_count < sizeof(ctx->types) / sizeof(ctx->types[0])) {
		ctx->types[ctx->type_count++] = event->type;
	}
	if (event->type == TAU_AI_EVENT_TEXT_DELTA && ctx->abort_on_text) {
		ctx->canceled = true;
	}
	if (event->type == TAU_AI_EVENT_THINKING_DELTA && event->delta != NULL) {
		ctx->saw_thinking = true;
		if (ctx->thinking_len + event->delta_len < sizeof(ctx->thinking)) {
			memcpy(ctx->thinking + ctx->thinking_len, event->delta, event->delta_len);
			ctx->thinking_len += event->delta_len;
			ctx->thinking[ctx->thinking_len] = '\0';
		}
	}
	if (event->type == TAU_AI_EVENT_TEXT_DELTA && event->delta != NULL) {
		if (ctx->text_len + event->delta_len < sizeof(ctx->text)) {
			memcpy(ctx->text + ctx->text_len, event->delta, event->delta_len);
			ctx->text_len += event->delta_len;
			ctx->text[ctx->text_len] = '\0';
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
	if (event->type == TAU_AI_EVENT_DONE && ctx->capture_assistant && !ctx->has_assistant &&
		event->message != NULL) {
		tau_err copy_err;

		tau_err_clear(&copy_err);
		if (tau_ai_message_copy(&ctx->assistant, event->message, &copy_err) == TAU_OK) {
			ctx->has_assistant = true;
		}
	}
}

static bool should_cancel(void *userdata) {
	return ((responses_ctx *)userdata)->canceled;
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

static void start_sse(tau_test_server **server, const char *sse, tau_err *err) {
	tau_test_response response;

	memset(&response, 0, sizeof(response));
	response.status = 200;
	response.content_type = "text/event-stream";
	response.body = sse;
	response.body_len = strlen(sse);
	TAU_CHECK_INT_EQ(tau_test_server_start(server, &response, err), TAU_OK);
}

static void test_text_stream(void) {
	static const char sse[] =
		"data: {\"type\":\"response.created\",\"response\":{\"id\":\"resp_1\",\"status\":\"in_progress\"}}\n\n"
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"message\",\"id\":\"msg_1\",\"role\":\"assistant\",\"content\":[]}}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\"Hello\"}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\" world\"}\n\n"
		"data: {\"type\":\"response.output_item.done\",\"output_index\":0,\"item\":{\"type\":\"message\",\"id\":\"msg_1\",\"role\":\"assistant\",\"content\":[{\"type\":\"output_text\",\"text\":\"Hello world\"}]}}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"id\":\"resp_1\",\"status\":\"completed\",\"usage\":{\"input_tokens\":10,\"output_tokens\":2,\"input_tokens_details\":{\"cached_tokens\":3}}}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];
	const char *request_body;

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	init_message(&user, TAU_AI_ROLE_USER, "Say hi");
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.system_prompt = "Be concise";
	options.messages = &user;
	options.message_len = 1;
	options.max_tokens = 64;
	options.thinking_level = "max";
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	TAU_CHECK_INT_EQ(ctx.type_count, 6);
	TAU_CHECK_INT_EQ(ctx.types[0], TAU_AI_EVENT_START);
	TAU_CHECK_INT_EQ(ctx.types[1], TAU_AI_EVENT_TEXT_START);
	TAU_CHECK_INT_EQ(ctx.types[2], TAU_AI_EVENT_TEXT_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[3], TAU_AI_EVENT_TEXT_DELTA);
	TAU_CHECK_INT_EQ(ctx.types[4], TAU_AI_EVENT_TEXT_END);
	TAU_CHECK_INT_EQ(ctx.types[5], TAU_AI_EVENT_DONE);
	TAU_CHECK_STR_EQ(ctx.text, "Hello world");
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_STOP);
	TAU_CHECK_STR_EQ(ctx.response_id, "resp_1");
	TAU_CHECK_STR_EQ(ctx.provider, "openai");
	TAU_CHECK_STR_EQ(ctx.model, "gpt-5");
	/* input_tokens includes cached tokens; tau reports them separately. */
	TAU_CHECK_INT_EQ(ctx.usage.input, 7);
	TAU_CHECK_INT_EQ(ctx.usage.output, 2);
	TAU_CHECK_INT_EQ(ctx.usage.cache_read, 3);
	TAU_CHECK_INT_EQ(ctx.content_len, 1);
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 1);
	TAU_CHECK_STR_EQ(tau_test_server_last_method(server), "POST");
	TAU_CHECK_STR_EQ(tau_test_server_last_path(server), "/responses");
	request_body = tau_test_server_last_body(server);
	TAU_CHECK(strstr(request_body, "\"model\":\"gpt-5\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"stream\":true") != NULL);
	TAU_CHECK(strstr(request_body, "\"store\":false") != NULL);
	TAU_CHECK(strstr(request_body, "\"max_output_tokens\":64") != NULL);
	TAU_CHECK(strstr(request_body, "\"instructions\":\"Be concise\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"input\":[{\"role\":\"user\",\"content\":"
								   "[{\"type\":\"input_text\",\"text\":\"Say hi\"}]}]") != NULL);
	TAU_CHECK(strstr(request_body,
					 "\"reasoning\":{\"effort\":\"high\",\"summary\":\"auto\"}") != NULL);
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_reasoning_tool_stream(void) {
	static const char sse[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"reasoning\",\"id\":\"rs_1\"}}\n\n"
		"data: {\"type\":\"response.reasoning_summary_text.delta\",\"output_index\":0,\"delta\":\"think\"}\n\n"
		"data: {\"type\":\"response.reasoning_summary_text.delta\",\"output_index\":0,\"delta\":\"ing\"}\n\n"
		"data: {\"type\":\"response.output_item.done\",\"output_index\":0,\"item\":{\"type\":\"reasoning\",\"id\":\"rs_1\",\"summary\":[{\"type\":\"summary_text\",\"text\":\"thinking\"}]}}\n\n"
		"data: {\"type\":\"response.output_item.added\",\"output_index\":1,\"item\":{\"type\":\"function_call\",\"id\":\"fc_1\",\"call_id\":\"call_1\",\"name\":\"read_file\",\"arguments\":\"\"}}\n\n"
		"data: {\"type\":\"response.function_call_arguments.delta\",\"output_index\":1,\"delta\":\"{\\\"path\\\":\"}\n\n"
		"data: {\"type\":\"response.function_call_arguments.delta\",\"output_index\":1,\"delta\":\"\\\"x\\\"}\"}\n\n"
		"data: {\"type\":\"response.function_call_arguments.done\",\"output_index\":1,\"arguments\":\"{\\\"path\\\":\\\"x\\\"}\"}\n\n"
		"data: {\"type\":\"response.output_item.done\",\"output_index\":1,\"item\":{\"type\":\"function_call\",\"id\":\"fc_1\",\"call_id\":\"call_1\",\"name\":\"read_file\",\"arguments\":\"{\\\"path\\\":\\\"x\\\"}\"}}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"id\":\"resp_2\",\"status\":\"completed\"}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	init_message(&user, TAU_AI_ROLE_USER, "read it");
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	TAU_CHECK(ctx.saw_thinking);
	TAU_CHECK_STR_EQ(ctx.thinking, "thinking");
	TAU_CHECK(ctx.saw_tool);
	TAU_CHECK_STR_EQ(ctx.tool_arguments, "{\"path\":\"x\"}");
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_TOOL_USE);
	TAU_CHECK_INT_EQ(ctx.content_len, 2);
	TAU_CHECK_INT_EQ(ctx.done_types[0], TAU_AI_CONTENT_THINKING);
	TAU_CHECK_INT_EQ(ctx.done_types[1], TAU_AI_CONTENT_TOOL_CALL);
	TAU_CHECK_STR_EQ(ctx.done_tool_id, "call_1|fc_1");
	TAU_CHECK_STR_EQ(ctx.done_tool_name, "read_file");
	TAU_CHECK_STR_EQ(ctx.done_tool_arguments, "{\"path\":\"x\"}");
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_request_shapes(void) {
	static const tau_ai_tool tools[] = {
		{"read_file", "Read a file",
		 "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},"
		 "\"required\":[\"path\"]}"},
	};
	static const char sse[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"message\"}}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\"ok\"}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"id\":\"resp_3\",\"status\":\"completed\"}}\n\n"
		"data: [DONE]\n\n";
	static const unsigned char image[] = {0x01, 0x02, 0x03};
	tau_ai_message messages[3];
	tau_ai_content *content;
	tau_ai_content *part;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];
	const char *request_body;

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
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
		TAU_CHECK_INT_EQ(tau_ai_content_set_tool_result(content, "call_1", "read_file", "", 0,
														 false, &err),
						 TAU_OK);
	}
	part = tau_ai_content_add_part(content, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(part != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(part, "caption", 7, &err), TAU_OK);
	part = tau_ai_content_add_part(content, TAU_AI_CONTENT_IMAGE, &err);
	TAU_CHECK(part != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_image(part, "image/png", image, sizeof(image), &err),
					 TAU_OK);
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.system_prompt = "sys";
	options.messages = messages;
	options.message_len = 3;
	options.tools = tools;
	options.tool_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	request_body = tau_test_server_last_body(server);
	TAU_CHECK(strstr(request_body, "\"instructions\":\"sys\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"type\":\"input_text\",\"text\":\"hello\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"type\":\"input_image\",\"detail\":\"auto\","
								   "\"image_url\":\"data:image/png;base64,AQID\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"type\":\"message\",\"role\":\"assistant\",\"content\":"
								   "[{\"type\":\"output_text\",\"text\":\"calling\","
								   "\"annotations\":[]}]") != NULL);
	TAU_CHECK(strstr(request_body, "\"type\":\"function_call\",\"call_id\":\"call_1\","
								   "\"name\":\"read_file\",\"arguments\":"
								   "\"{\\\"path\\\":\\\"x\\\"}\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"type\":\"function_call_output\",\"call_id\":\"call_1\","
								   "\"output\":[{\"type\":\"input_text\",\"text\":\"caption\"},"
								   "{\"type\":\"input_image\",\"detail\":\"auto\","
								   "\"image_url\":\"data:image/png;base64,AQID\"}]") != NULL);
	TAU_CHECK(strstr(request_body, "\"tools\":[{\"type\":\"function\",\"name\":\"read_file\","
								   "\"description\":\"Read a file\",\"parameters\":"
								   "{\"type\":\"object\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"required\":[\"path\"]") != NULL);
	tau_ai_message_free(&messages[0]);
	tau_ai_message_free(&messages[1]);
	tau_ai_message_free(&messages[2]);
	tau_test_server_stop(server);
}

static void test_incomplete_length(void) {
	static const char sse[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"message\"}}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\"cut\"}\n\n"
		"data: {\"type\":\"response.incomplete\",\"response\":{\"id\":\"resp_4\",\"status\":\"incomplete\",\"incomplete_details\":{\"reason\":\"max_output_tokens\"}}}\n\n";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	init_message(&user, TAU_AI_ROLE_USER, "long");
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_LENGTH);
	TAU_CHECK_STR_EQ(ctx.text, "cut");
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_failed_response(void) {
	static const char sse[] =
		"data: {\"type\":\"response.failed\",\"response\":{\"id\":\"resp_5\",\"status\":\"failed\",\"error\":{\"code\":\"server_error\",\"message\":\"boom\"}}}\n\n";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	init_message(&user, TAU_AI_ROLE_USER, "hello");
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_ERR_PROVIDER);
	TAU_CHECK_INT_EQ(ctx.types[ctx.type_count - 1], TAU_AI_EVENT_ERROR);
	TAU_CHECK_STR_EQ(ctx.error, "server_error: boom");
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_stream_without_terminal(void) {
	static const char sse[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"message\"}}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\"partial\"}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	init_message(&user, TAU_AI_ROLE_USER, "hello");
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_ERR_PROVIDER);
	TAU_CHECK_INT_EQ(ctx.types[ctx.type_count - 1], TAU_AI_EVENT_ERROR);
	TAU_CHECK(strstr(ctx.error, "terminal response event") != NULL);
	TAU_CHECK_STR_EQ(ctx.text, "partial");
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_cancel_stream(void) {
	static const char sse[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"message\"}}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\"first\"}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\"second\"}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"status\":\"completed\"}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	responses_ctx ctx;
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
	init_message(&user, TAU_AI_ROLE_USER, "cancel");
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	options.max_retries = 3;
	options.should_abort = should_cancel;
	options.abort_ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_ERR_CANCELED);
	TAU_CHECK(ctx.canceled);
	TAU_CHECK_STR_EQ(ctx.text, "first");
	TAU_CHECK_INT_EQ(ctx.types[ctx.type_count - 1], TAU_AI_EVENT_ERROR);
	TAU_CHECK_STR_EQ(ctx.error, "Operation aborted");
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 1);
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_http_error(void) {
	static const char body[] =
		"{\"error\":{\"type\":\"invalid_request_error\",\"message\":\"bad key\"}}";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_response response;
	tau_test_server *server = NULL;
	responses_ctx ctx;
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
	options.model = "gpt-5";
	options.api_key = "bad";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_ERR_PROVIDER);
	TAU_CHECK_INT_EQ(ctx.type_count, 1);
	TAU_CHECK_INT_EQ(ctx.types[0], TAU_AI_EVENT_ERROR);
	TAU_CHECK_STR_EQ(ctx.error, "bad key");
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_retry_success(void) {
	static const char error_body[] =
		"{\"error\":{\"type\":\"server_error\",\"message\":\"busy\"}}";
	static const char sse[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"message\"}}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\"retried\"}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"status\":\"completed\"}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_response responses[2];
	tau_test_server *server = NULL;
	responses_ctx ctx;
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
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	options.max_retries = 1;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	TAU_CHECK_STR_EQ(ctx.text, "retried");
	TAU_CHECK_INT_EQ(ctx.reason, TAU_AI_STOP_STOP);
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 2);
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_invalid(void) {
	tau_ai_openai_responses_options options;
	tau_err err;

	memset(&options, 0, sizeof(options));
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(NULL, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_ERR_INVALID);
	options.model = "m";
	options.api_key = "k";
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_ERR_INVALID);
	options.on_event = record;
	options.message_len = 1;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_ERR_INVALID);
}


static void test_reasoning_replay_two_turns(void) {
	static const char turn1[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"reasoning\",\"id\":\"rs_1\"}}\n\n"
		"data: {\"type\":\"response.reasoning_summary_text.delta\",\"output_index\":0,\"delta\":\"plan\"}\n\n"
		"data: {\"type\":\"response.output_item.done\",\"output_index\":0,\"item\":{\"type\":\"reasoning\",\"id\":\"rs_1\",\"summary\":[{\"type\":\"summary_text\",\"text\":\"plan\"}],\"encrypted_content\":\"enc1\"}}\n\n"
		"data: {\"type\":\"response.output_item.added\",\"output_index\":1,\"item\":{\"type\":\"function_call\",\"id\":\"fc_1\",\"call_id\":\"call_1\",\"name\":\"read_file\",\"arguments\":\"\"}}\n\n"
		"data: {\"type\":\"response.function_call_arguments.delta\",\"output_index\":1,\"delta\":\"{\\\"path\\\":\\\"x\\\"}\"}\n\n"
		"data: {\"type\":\"response.function_call_arguments.done\",\"output_index\":1,\"arguments\":\"{\\\"path\\\":\\\"x\\\"}\"}\n\n"
		"data: {\"type\":\"response.output_item.done\",\"output_index\":1,\"item\":{\"type\":\"function_call\",\"id\":\"fc_1\",\"call_id\":\"call_1\",\"name\":\"read_file\",\"arguments\":\"{\\\"path\\\":\\\"x\\\"}\"}}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"id\":\"resp_1\",\"status\":\"completed\"}}\n\n"
		"data: [DONE]\n\n";
	static const char turn2[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"message\"}}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\"done\"}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"id\":\"resp_2\",\"status\":\"completed\"}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message messages[3];
	tau_ai_content *content;
	tau_ai_openai_responses_options options;
	tau_test_response responses[2];
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];
	const char *request_body;
	const char *reasoning_pos;
	const char *call_pos;

	memset(&responses, 0, sizeof(responses));
	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	responses[0].status = 200;
	responses[0].content_type = "text/event-stream";
	responses[0].body = turn1;
	responses[0].body_len = strlen(turn1);
	responses[1].status = 200;
	responses[1].content_type = "text/event-stream";
	responses[1].body = turn2;
	responses[1].body_len = strlen(turn2);
	ctx.capture_assistant = true;
	init_message(&messages[0], TAU_AI_ROLE_USER, "read it");
	TAU_CHECK_INT_EQ(tau_test_server_start_sequence(&server, responses, 2, &err), TAU_OK);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &messages[0];
	options.message_len = 1;
	options.thinking_level = "high";
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	TAU_CHECK(ctx.has_assistant);
	TAU_CHECK_INT_EQ(ctx.assistant.content_len, 2);
	TAU_CHECK_INT_EQ(ctx.assistant.content[0].type, TAU_AI_CONTENT_THINKING);
	TAU_CHECK(ctx.assistant.content[0].signature != NULL);
	if (ctx.assistant.content[0].signature != NULL) {
		TAU_CHECK(strstr(ctx.assistant.content[0].signature, "\"encrypted_content\":\"enc1\"") != NULL);
	}
	TAU_CHECK_STR_EQ(ctx.assistant.content[1].tool_call_id, "call_1|fc_1");

	/* Second turn: replay the captured assistant turn plus the tool result. */
	messages[1] = ctx.assistant;
	memset(&ctx.assistant, 0, sizeof(ctx.assistant));
	ctx.has_assistant = false;
	ctx.capture_assistant = false;
	tau_ai_message_init(&messages[2], TAU_AI_ROLE_TOOL_RESULT, 0);
	content = tau_ai_message_add(&messages[2], TAU_AI_CONTENT_TOOL_RESULT, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_tool_result(content, "call_1|fc_1", "read_file", "ok",
														 2, false, &err),
						 TAU_OK);
	}
	options.messages = messages;
	options.message_len = 3;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 2);
	request_body = tau_test_server_last_body(server);
	TAU_CHECK(strstr(request_body, "\"include\":[\"reasoning.encrypted_content\"]") != NULL);
	TAU_CHECK(strstr(request_body, "\"type\":\"reasoning\",\"id\":\"rs_1\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"encrypted_content\":\"enc1\"") != NULL);
	TAU_CHECK(strstr(request_body,
					 "\"type\":\"function_call\",\"id\":\"fc_1\",\"call_id\":\"call_1\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"type\":\"function_call_output\",\"call_id\":\"call_1\"") != NULL);
	reasoning_pos = strstr(request_body, "\"type\":\"reasoning\"");
	call_pos = strstr(request_body, "\"type\":\"function_call\"");
	TAU_CHECK(reasoning_pos != NULL && call_pos != NULL && reasoning_pos < call_pos);
	if (ctx.has_assistant) {
		tau_ai_message_free(&ctx.assistant);
	}
	tau_ai_message_free(&messages[0]);
	tau_ai_message_free(&messages[1]);
	tau_ai_message_free(&messages[2]);
	tau_test_server_stop(server);
}

static void test_reasoning_backfill_from_completed(void) {
	static const char sse[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"reasoning\",\"id\":\"rs_2\"}}\n\n"
		"data: {\"type\":\"response.output_item.done\",\"output_index\":0,\"item\":{\"type\":\"reasoning\",\"id\":\"rs_2\",\"summary\":[{\"type\":\"summary_text\",\"text\":\"plan\"}]}}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"id\":\"resp_3\",\"status\":\"completed\",\"output\":[{\"type\":\"reasoning\",\"id\":\"rs_2\",\"summary\":[{\"type\":\"summary_text\",\"text\":\"plan\"}],\"encrypted_content\":\"enc2\"}]}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	ctx.capture_assistant = true;
	init_message(&user, TAU_AI_ROLE_USER, "think");
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.thinking_level = "high";
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	TAU_CHECK(ctx.has_assistant);
	TAU_CHECK_INT_EQ(ctx.assistant.content_len, 1);
	TAU_CHECK(ctx.assistant.content[0].signature != NULL);
	if (ctx.assistant.content[0].signature != NULL) {
		TAU_CHECK(strstr(ctx.assistant.content[0].signature, "\"encrypted_content\":\"enc2\"") != NULL);
	}
	tau_ai_message_free(&user);
	if (ctx.has_assistant) {
		tau_ai_message_free(&ctx.assistant);
	}
	tau_test_server_stop(server);
}

static void test_reasoning_replay_requires_paired_ids(void) {
	static const char sse[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"message\"}}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\"ok\"}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"status\":\"completed\"}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message messages[3];
	tau_ai_content *content;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];
	const char *request_body;

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	init_message(&messages[0], TAU_AI_ROLE_USER, "go");
	tau_ai_message_init(&messages[1], TAU_AI_ROLE_ASSISTANT, 0);
	content = tau_ai_message_add(&messages[1], TAU_AI_CONTENT_THINKING, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_thinking(
							 content, "plan", 4,
							 "{\"type\":\"reasoning\",\"id\":\"rs_x\",\"encrypted_content\":\"e\"}",
							 &err),
						 TAU_OK);
	}
	content = tau_ai_message_add(&messages[1], TAU_AI_CONTENT_TOOL_CALL, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_tool_call(content, "call_1", "read_file", "{}", &err),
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
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = messages;
	options.message_len = 3;
	options.thinking_level = "high";
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	request_body = tau_test_server_last_body(server);
	TAU_CHECK(strstr(request_body, "\"type\":\"reasoning\"") == NULL);
	TAU_CHECK(strstr(request_body, "\"type\":\"function_call\",\"id\"") == NULL);
	TAU_CHECK(strstr(request_body, "\"type\":\"function_call\",\"call_id\":\"call_1\"") != NULL);
	TAU_CHECK(strstr(request_body, "\"type\":\"function_call_output\",\"call_id\":\"call_1\"") != NULL);
	tau_ai_message_free(&messages[0]);
	tau_ai_message_free(&messages[1]);
	tau_ai_message_free(&messages[2]);
	tau_test_server_stop(server);
}


static void test_reasoning_multi_backfill(void) {
	static const char sse[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"reasoning\",\"id\":\"rs_a\"}}\n\n"
		"data: {\"type\":\"response.output_item.done\",\"output_index\":0,\"item\":{\"type\":\"reasoning\",\"id\":\"rs_a\",\"summary\":[]}}\n\n"
		"data: {\"type\":\"response.output_item.added\",\"output_index\":1,\"item\":{\"type\":\"reasoning\",\"id\":\"rs_b\"}}\n\n"
		"data: {\"type\":\"response.output_item.done\",\"output_index\":1,\"item\":{\"type\":\"reasoning\",\"id\":\"rs_b\",\"summary\":[]}}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"id\":\"resp_m\",\"status\":\"completed\",\"output\":[{\"type\":\"reasoning\",\"id\":\"rs_a\",\"summary\":[],\"encrypted_content\":\"enc-a\"},{\"type\":\"reasoning\",\"id\":\"rs_b\",\"summary\":[],\"encrypted_content\":\"enc-b\"}]}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	ctx.capture_assistant = true;
	init_message(&user, TAU_AI_ROLE_USER, "think twice");
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.thinking_level = "high";
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	TAU_CHECK(ctx.has_assistant);
	TAU_CHECK_INT_EQ(ctx.assistant.content_len, 2);
	if (ctx.assistant.content_len == 2) {
		TAU_CHECK(ctx.assistant.content[0].signature != NULL);
		TAU_CHECK(ctx.assistant.content[1].signature != NULL);
		if (ctx.assistant.content[0].signature != NULL) {
			TAU_CHECK(strstr(ctx.assistant.content[0].signature,
							 "\"encrypted_content\":\"enc-a\"") != NULL);
		}
		if (ctx.assistant.content[1].signature != NULL) {
			TAU_CHECK(strstr(ctx.assistant.content[1].signature,
							 "\"encrypted_content\":\"enc-b\"") != NULL);
		}
	}
	if (ctx.has_assistant) {
		tau_ai_message_free(&ctx.assistant);
	}
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_reasoning_deltas_survive_empty_summary(void) {
	static const char sse[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"reasoning\",\"id\":\"rs_c\"}}\n\n"
		"data: {\"type\":\"response.reasoning_summary_text.delta\",\"output_index\":0,\"delta\":\"kept\"}\n\n"
		"data: {\"type\":\"response.output_item.done\",\"output_index\":0,\"item\":{\"type\":\"reasoning\",\"id\":\"rs_c\",\"encrypted_content\":\"enc-c\"}}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"status\":\"completed\"}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	ctx.capture_assistant = true;
	init_message(&user, TAU_AI_ROLE_USER, "think");
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.thinking_level = "high";
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	TAU_CHECK(ctx.has_assistant);
	TAU_CHECK_INT_EQ(ctx.assistant.content_len, 1);
	if (ctx.assistant.content_len == 1) {
		TAU_CHECK_STR_EQ(ctx.assistant.content[0].text, "kept");
	}
	if (ctx.has_assistant) {
		tau_ai_message_free(&ctx.assistant);
	}
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_aborted_assistant_skipped(void) {
	static const char sse[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"message\"}}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\"ok\"}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"status\":\"completed\"}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message messages[3];
	tau_ai_content *content;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];
	const char *request_body;

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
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
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = messages;
	options.message_len = 3;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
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
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"message\"}}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\"local\"}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"status\":\"completed\"}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];
	const char *headers;

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	init_message(&user, TAU_AI_ROLE_USER, "hi");
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "local-model";
	options.api_key = "";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	TAU_CHECK_STR_EQ(ctx.text, "local");
	headers = tau_test_server_last_headers(server);
	TAU_CHECK(headers != NULL);
	if (headers != NULL) {
		TAU_CHECK(strstr(headers, "Authorization") == NULL);
	}
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

static void test_min_output_tokens(void) {
	static const char sse[] =
		"data: {\"type\":\"response.output_item.added\",\"output_index\":0,\"item\":{\"type\":\"message\"}}\n\n"
		"data: {\"type\":\"response.output_text.delta\",\"output_index\":0,\"delta\":\"ok\"}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"status\":\"completed\"}}\n\n"
		"data: [DONE]\n\n";
	tau_ai_message user;
	tau_ai_openai_responses_options options;
	tau_test_server *server = NULL;
	responses_ctx ctx;
	tau_err err;
	char base_url[128];

	memset(&options, 0, sizeof(options));
	memset(&ctx, 0, sizeof(ctx));
	init_message(&user, TAU_AI_ROLE_USER, "hi");
	start_sse(&server, sse, &err);
	make_url(base_url, sizeof(base_url), tau_test_server_port(server));
	options.model = "gpt-5";
	options.api_key = "test-key";
	options.base_url = base_url;
	options.messages = &user;
	options.message_len = 1;
	options.max_tokens = 1;
	options.on_event = record;
	options.ctx = &ctx;
	TAU_CHECK_INT_EQ(tau_ai_openai_responses_stream(&options, &err), TAU_OK);
	TAU_CHECK(strstr(tau_test_server_last_body(server), "\"max_output_tokens\":16") != NULL);
	tau_ai_message_free(&user);
	tau_test_server_stop(server);
}

int main(void) {
	test_text_stream();
	test_reasoning_tool_stream();
	test_reasoning_replay_two_turns();
	test_reasoning_backfill_from_completed();
	test_reasoning_replay_requires_paired_ids();
	test_reasoning_multi_backfill();
	test_reasoning_deltas_survive_empty_summary();
	test_min_output_tokens();
	test_aborted_assistant_skipped();
	test_keyless_no_auth();
	test_request_shapes();
	test_incomplete_length();
	test_failed_response();
	test_stream_without_terminal();
	test_cancel_stream();
	test_http_error();
	test_retry_success();
	test_invalid();
	TAU_TEST_REPORT("test_openai_responses");
}
