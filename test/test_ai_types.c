#include "ai/types.h"
#include "test.h"

#include <string.h>

static void test_content(void) {
	tau_ai_content content;
	tau_err err;
	const unsigned char image[] = {0x00, 0x01, 0xff, 0x42};

	tau_ai_content_init(&content, TAU_AI_CONTENT_TEXT);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(&content, "hello", 5, &err), TAU_OK);
	TAU_CHECK_INT_EQ(content.type, TAU_AI_CONTENT_TEXT);
	TAU_CHECK_STR_EQ(content.text, "hello");
	TAU_CHECK_INT_EQ(content.text_len, 5);
	tau_ai_content_free(&content);
	TAU_CHECK(content.text == NULL);
	TAU_CHECK_INT_EQ(content.type, TAU_AI_CONTENT_TEXT);

	TAU_CHECK_INT_EQ(tau_ai_content_set_thinking(&content, "why", 3, "sig", &err), TAU_OK);
	TAU_CHECK_INT_EQ(content.type, TAU_AI_CONTENT_THINKING);
	TAU_CHECK_STR_EQ(content.text, "why");
	TAU_CHECK_STR_EQ(content.signature, "sig");
	TAU_CHECK_INT_EQ(tau_ai_content_set_thinking(&content, "again", 5, NULL, &err), TAU_OK);
	TAU_CHECK(content.signature == NULL);
	tau_ai_content_free(&content);

	TAU_CHECK_INT_EQ(tau_ai_content_set_image(&content, "image/png", image, sizeof(image), &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(content.type, TAU_AI_CONTENT_IMAGE);
	TAU_CHECK_STR_EQ(content.mime_type, "image/png");
	TAU_CHECK_INT_EQ(content.data_len, sizeof(image));
	TAU_CHECK_MEM_EQ(content.data, image, sizeof(image));
	tau_ai_content_free(&content);

	TAU_CHECK_INT_EQ(tau_ai_content_set_tool_call(&content, "call-1", "read_file",
												  "{\"path\":\"x\"}", &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(content.type, TAU_AI_CONTENT_TOOL_CALL);
	TAU_CHECK_STR_EQ(content.tool_call_id, "call-1");
	TAU_CHECK_STR_EQ(content.tool_name, "read_file");
	TAU_CHECK_STR_EQ(content.arguments_json, "{\"path\":\"x\"}");
	tau_ai_content_free(&content);

	TAU_CHECK_INT_EQ(tau_ai_content_set_tool_result(&content, "call-1", "read_file", "data", 4, true,
													&err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(content.type, TAU_AI_CONTENT_TOOL_RESULT);
	TAU_CHECK_STR_EQ(content.tool_call_id, "call-1");
	TAU_CHECK_STR_EQ(content.tool_name, "read_file");
	TAU_CHECK_STR_EQ(content.text, "data");
	TAU_CHECK(content.is_error);
	tau_ai_content_free(&content);

	TAU_CHECK_INT_EQ(tau_ai_content_set_text(&content, "x", 1, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(NULL, "x", 1, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_content_set_image(&content, NULL, image, sizeof(image), &err),
					 TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_content_set_tool_call(&content, NULL, "x", "{}", &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_content_set_tool_result(&content, NULL, "x", "y", 1, false, &err),
					 TAU_ERR_INVALID);
	tau_ai_content_free(&content);
}

static void test_message(void) {
	tau_ai_message message;
	tau_ai_content *content;
	tau_err err;
	size_t i;

	tau_ai_message_init(&message, TAU_AI_ROLE_ASSISTANT, 1234);
	TAU_CHECK_INT_EQ(message.role, TAU_AI_ROLE_ASSISTANT);
	TAU_CHECK_INT_EQ(message.stop_reason, TAU_AI_STOP_PENDING);
	TAU_CHECK_INT_EQ(message.timestamp_ms, 1234);

	for (i = 0; i < 9; i++) {
		content = tau_ai_message_add(&message, TAU_AI_CONTENT_TEXT, &err);
		TAU_CHECK(content != NULL);
		if (content != NULL) {
			TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "x", 1, &err), TAU_OK);
		}
	}
	TAU_CHECK_INT_EQ(message.content_len, 9);
	TAU_CHECK(message.content_cap >= 9);
	TAU_CHECK_INT_EQ(tau_ai_message_add(NULL, TAU_AI_CONTENT_TEXT, &err) == NULL, 1);

	TAU_CHECK_INT_EQ(tau_ai_message_set_meta(&message, "anthropic", "claude-test", &err), TAU_OK);
	TAU_CHECK_STR_EQ(message.provider, "anthropic");
	TAU_CHECK_STR_EQ(message.model, "claude-test");
	TAU_CHECK_INT_EQ(tau_ai_message_set_meta(&message, "openai", NULL, &err), TAU_OK);
	TAU_CHECK_STR_EQ(message.provider, "openai");
	TAU_CHECK(message.model == NULL);
	TAU_CHECK_INT_EQ(tau_ai_message_set_meta(NULL, "x", "y", &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_message_set_response_id(&message, "msg_1", &err), TAU_OK);
	TAU_CHECK_STR_EQ(message.response_id, "msg_1");
	TAU_CHECK_INT_EQ(tau_ai_message_set_response_id(&message, NULL, &err), TAU_OK);
	TAU_CHECK(message.response_id == NULL);
	TAU_CHECK_INT_EQ(tau_ai_message_set_error(&message, "boom", &err), TAU_OK);
	TAU_CHECK_STR_EQ(message.error_message, "boom");
	TAU_CHECK_INT_EQ(message.stop_reason, TAU_AI_STOP_ERROR);
	TAU_CHECK_INT_EQ(tau_ai_message_set_error(&message, NULL, &err), TAU_OK);
	TAU_CHECK(message.error_message == NULL);
	TAU_CHECK_INT_EQ(message.stop_reason, TAU_AI_STOP_PENDING);

	tau_ai_message_free(&message);
	TAU_CHECK(message.content == NULL);
	TAU_CHECK_INT_EQ(message.content_len, 0);
	TAU_CHECK(message.provider == NULL);
	TAU_CHECK(message.model == NULL);
}

static void test_copy(void) {
	tau_ai_message source;
	tau_ai_message copy;
	tau_ai_content *content;
	tau_err err;

	tau_ai_message_init(&source, TAU_AI_ROLE_ASSISTANT, 99);
	TAU_CHECK_INT_EQ(tau_ai_message_set_meta(&source, "openai", "gpt-test", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_ai_message_set_response_id(&source, "resp_1", &err), TAU_OK);
	source.usage.input = 10;
	source.usage.output = 2;
	source.usage.cache_read = 3;
	source.stop_reason = TAU_AI_STOP_TOOL_USE;
	content = tau_ai_message_add(&source, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "hello", 5, &err), TAU_OK);
	content = tau_ai_message_add(&source, TAU_AI_CONTENT_TOOL_CALL, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_tool_call(content, "call_1", "read_file",
												  "{\"path\":\"x\"}", &err),
					 TAU_OK);

	TAU_CHECK_INT_EQ(tau_ai_message_copy(NULL, &source, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_message_copy(&copy, NULL, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_message_copy(&copy, &source, &err), TAU_OK);
	TAU_CHECK_INT_EQ(copy.role, TAU_AI_ROLE_ASSISTANT);
	TAU_CHECK_INT_EQ(copy.timestamp_ms, 99);
	TAU_CHECK_INT_EQ(copy.stop_reason, TAU_AI_STOP_TOOL_USE);
	TAU_CHECK_STR_EQ(copy.provider, "openai");
	TAU_CHECK_STR_EQ(copy.model, "gpt-test");
	TAU_CHECK_STR_EQ(copy.response_id, "resp_1");
	TAU_CHECK_INT_EQ(copy.usage.input, 10);
	TAU_CHECK_INT_EQ(copy.usage.output, 2);
	TAU_CHECK_INT_EQ(copy.usage.cache_read, 3);
	TAU_CHECK_INT_EQ(copy.content_len, 2);
	TAU_CHECK_STR_EQ(copy.content[0].text, "hello");
	TAU_CHECK_STR_EQ(copy.content[1].arguments_json, "{\"path\":\"x\"}");
	TAU_CHECK(source.content[0].text != copy.content[0].text);
	tau_ai_message_free(&copy);
	tau_ai_message_free(&source);
}

static void test_copy_tool_result_parts(void) {
	static const unsigned char image[] = {0x01, 0x02, 0x03};
	tau_ai_message source;
	tau_ai_message copy;
	tau_ai_content *content;
	tau_ai_content *part;
	tau_err err;

	tau_ai_message_init(&source, TAU_AI_ROLE_TOOL_RESULT, 5);
	content = tau_ai_message_add(&source, TAU_AI_CONTENT_TOOL_RESULT, &err);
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
	TAU_CHECK_INT_EQ(tau_ai_message_copy(&copy, &source, &err), TAU_OK);
	TAU_CHECK_INT_EQ(copy.content_len, 1);
	TAU_CHECK_INT_EQ(copy.content[0].part_len, 2);
	TAU_CHECK_INT_EQ(copy.content[0].parts[0].type, TAU_AI_CONTENT_TEXT);
	TAU_CHECK_STR_EQ(copy.content[0].parts[0].text, "caption");
	TAU_CHECK_INT_EQ(copy.content[0].parts[1].type, TAU_AI_CONTENT_IMAGE);
	TAU_CHECK_STR_EQ(copy.content[0].parts[1].mime_type, "image/png");
	TAU_CHECK_MEM_EQ(copy.content[0].parts[1].data, image, sizeof(image));
	TAU_CHECK(source.content[0].parts[0].text != copy.content[0].parts[0].text);
	TAU_CHECK(source.content[0].parts[1].data != copy.content[0].parts[1].data);
	tau_ai_message_free(&copy);
	tau_ai_message_free(&source);
}

static void test_names(void) {
	TAU_CHECK_STR_EQ(tau_ai_role_name(TAU_AI_ROLE_SYSTEM), "system");
	TAU_CHECK_STR_EQ(tau_ai_role_name(TAU_AI_ROLE_USER), "user");
	TAU_CHECK_STR_EQ(tau_ai_role_name(TAU_AI_ROLE_ASSISTANT), "assistant");
	TAU_CHECK_STR_EQ(tau_ai_role_name(TAU_AI_ROLE_TOOL_RESULT), "toolResult");
	TAU_CHECK_STR_EQ(tau_ai_role_name((tau_ai_role)99), "unknown");
	TAU_CHECK_STR_EQ(tau_ai_stop_reason_name(TAU_AI_STOP_PENDING), "pending");
	TAU_CHECK_STR_EQ(tau_ai_stop_reason_name(TAU_AI_STOP_TOOL_USE), "toolUse");
	TAU_CHECK_STR_EQ(tau_ai_stop_reason_name(TAU_AI_STOP_ABORTED), "aborted");
	TAU_CHECK_STR_EQ(tau_ai_event_type_name(TAU_AI_EVENT_TEXT_DELTA), "text_delta");
	TAU_CHECK_STR_EQ(tau_ai_event_type_name(TAU_AI_EVENT_TOOLCALL_END), "toolcall_end");
	TAU_CHECK_STR_EQ(tau_ai_content_type_name(TAU_AI_CONTENT_TOOL_RESULT), "toolResult");
	TAU_CHECK_STR_EQ(tau_ai_content_type_name((tau_ai_content_type)99), "unknown");
}

int main(void) {
	test_content();
	test_message();
	test_copy();
	test_copy_tool_result_parts();
	test_names();
	TAU_TEST_REPORT("test_ai_types");
}
