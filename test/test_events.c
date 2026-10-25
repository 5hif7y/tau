#include "agent/types.h"
#include "coding/events.h"
#include "core/str.h"
#include "test.h"

#include "yyjson.h"

#include <string.h>

static bool valid_json(const tau_str *json) {
	yyjson_doc *doc = yyjson_read(json->data, json->len, YYJSON_READ_NOFLAG);
	bool ok = doc != NULL;

	yyjson_doc_free(doc);
	return ok;
}

static void test_message_events(void) {
	tau_ai_message message;
	tau_ai_content *content;
	tau_agent_event event;
	tau_ai_event ai_event;
	tau_str json;
	tau_err err;

	tau_str_init(&json);
	tau_ai_message_init(&message, TAU_AI_ROLE_USER, 100);
	content = tau_ai_message_add(&message, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "hello", 5, &err), TAU_OK);

	memset(&event, 0, sizeof(event));
	event.type = TAU_AGENT_EVENT_MESSAGE_START;
	event.message = &message;
	TAU_CHECK_INT_EQ(tau_agent_event_to_json(&event, &json, &err), TAU_OK);
	TAU_CHECK(valid_json(&json));
	TAU_CHECK(strstr(json.data, "\"type\":\"message_start\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"role\":\"user\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"hello\"") != NULL);

	tau_str_clear(&json);
	memset(&ai_event, 0, sizeof(ai_event));
	ai_event.type = TAU_AI_EVENT_TEXT_DELTA;
	ai_event.content_index = 0;
	ai_event.delta = "he";
	ai_event.delta_len = 2;
	event.type = TAU_AGENT_EVENT_MESSAGE_UPDATE;
	event.message = &message;
	event.ai_event = &ai_event;
	TAU_CHECK_INT_EQ(tau_agent_event_to_json(&event, &json, &err), TAU_OK);
	TAU_CHECK(valid_json(&json));
	TAU_CHECK(strstr(json.data, "\"type\":\"message_update\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"assistantMessageEvent\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"type\":\"text_delta\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"delta\":\"he\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"usage\":{") != NULL);

	tau_ai_message_free(&message);
	tau_str_free(&json);
}

static void test_tool_events(void) {
	tau_agent_tool_call call;
	tau_agent_tool_result result;
	tau_agent_event event;
	tau_str json;
	tau_err err;
	char result_text[] = "contents";

	memset(&call, 0, sizeof(call));
	call.id = "call1";
	call.name = "read";
	call.arguments_json = "{\"path\":\"a.txt\"}";
	memset(&result, 0, sizeof(result));
	result.text = result_text;
	result.text_len = 8;
	result.is_error = false;
	result.duration_ms = 12;

	tau_str_init(&json);
	memset(&event, 0, sizeof(event));
	event.type = TAU_AGENT_EVENT_TOOL_EXECUTION_START;
	event.tool_call = &call;
	TAU_CHECK_INT_EQ(tau_agent_event_to_json(&event, &json, &err), TAU_OK);
	TAU_CHECK(valid_json(&json));
	TAU_CHECK(strstr(json.data, "\"type\":\"tool_execution_start\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"toolCallId\":\"call1\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"toolName\":\"read\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"args\":{\"path\":\"a.txt\"}") != NULL);

	tau_str_clear(&json);
	event.type = TAU_AGENT_EVENT_TOOL_EXECUTION_END;
	event.tool_result = &result;
	event.is_error = false;
	event.duration_ms = 12;
	TAU_CHECK_INT_EQ(tau_agent_event_to_json(&event, &json, &err), TAU_OK);
	TAU_CHECK(valid_json(&json));
	TAU_CHECK(strstr(json.data, "\"type\":\"tool_execution_end\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"result\":{\"content\":[{\"type\":\"text\","
							 "\"text\":\"contents\"}]") != NULL);
	TAU_CHECK(strstr(json.data, "\"isError\":false") != NULL);
	TAU_CHECK(strstr(json.data, "\"durationMs\":12") != NULL);

	tau_str_free(&json);
}

static void test_agent_end(void) {
	tau_ai_message messages[2];
	tau_ai_content *content;
	tau_agent_event event;
	tau_str json;
	tau_err err;

	tau_str_init(&json);
	tau_ai_message_init(&messages[0], TAU_AI_ROLE_USER, 1);
	content = tau_ai_message_add(&messages[0], TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "q", 1, &err), TAU_OK);
	tau_ai_message_init(&messages[1], TAU_AI_ROLE_ASSISTANT, 2);
	content = tau_ai_message_add(&messages[1], TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "a", 1, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_ai_message_set_meta(&messages[1], "faux", "faux", &err), TAU_OK);

	memset(&event, 0, sizeof(event));
	event.type = TAU_AGENT_EVENT_END;
	event.messages = messages;
	event.message_len = 2;
	TAU_CHECK_INT_EQ(tau_agent_event_to_json(&event, &json, &err), TAU_OK);
	TAU_CHECK(valid_json(&json));
	TAU_CHECK(strstr(json.data, "\"type\":\"agent_end\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"messages\":[") != NULL);
	TAU_CHECK(strstr(json.data, "\"role\":\"assistant\"") != NULL);

	tau_ai_message_free(&messages[0]);
	tau_ai_message_free(&messages[1]);
	tau_str_free(&json);
}

int main(void) {
	test_message_events();
	test_tool_events();
	test_agent_end();
	TAU_TEST_REPORT("test_events");
}
