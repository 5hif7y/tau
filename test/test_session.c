#include "ai/types.h"
#include "coding/session.h"
#include "core/buf.h"
#include "core/str.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "test.h"

#include "yyjson.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool file_contains(const char *path, const char *needle) {
	tau_buf buf;
	tau_err err;
	bool found = false;

	tau_buf_init(&buf);
	if (tau_fs_read_file(path, &buf, &err) == TAU_OK) {
		char *text = (char *)malloc(buf.len + 1);

		if (text != NULL) {
			memcpy(text, buf.data, buf.len);
			text[buf.len] = '\0';
			found = strstr(text, needle) != NULL;
			free(text);
		}
	}
	tau_buf_free(&buf);
	return found;
}

static void init_text_message(tau_ai_message *message, tau_ai_role role, int64_t timestamp,
							 const char *text) {
	tau_ai_content *content;
	tau_err err;

	tau_ai_message_init(message, role, timestamp);
	content = tau_ai_message_add(message, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, text, strlen(text), &err), TAU_OK);
	}
}

static void test_header_and_message_roundtrip(void) {
	tau_str dir;
	tau_str path;
	tau_session *session = NULL;
	tau_session *loaded = NULL;
	tau_session_entry_view view;
	tau_ai_message user;
	tau_ai_message assistant;
	tau_ai_message empty;
	tau_ai_content *content;
	tau_err err;
	char *user_id = NULL;
	char *assistant_id = NULL;
	char *model_id = NULL;
	char *thinking_id = NULL;

	tau_str_init(&dir);
	tau_str_init(&path);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "session.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir.data, path.data, &session, &err), TAU_OK);
	TAU_CHECK(session != NULL);
	TAU_CHECK(tau_session_id(session) != NULL);
	TAU_CHECK_STR_EQ(tau_session_path(session), path.data);
	TAU_CHECK_STR_EQ(tau_session_cwd(session), dir.data);
	TAU_CHECK(tau_session_leaf_id(session) == NULL);
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 0);

	{
		tau_str header;

		tau_str_init(&header);
		TAU_CHECK_INT_EQ(tau_session_header_json(session, &header, &err), TAU_OK);
		TAU_CHECK(strstr(header.data, "\"type\":\"session\"") != NULL);
		TAU_CHECK(strstr(header.data, "\"version\":3") != NULL);
		TAU_CHECK(strstr(header.data, tau_session_id(session)) != NULL);
		tau_str_free(&header);
	}

	tau_ai_message_init(&user, TAU_AI_ROLE_USER, 1234);
	content = tau_ai_message_add(&user, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "hello", 5, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &user, &user_id, &err), TAU_OK);
	TAU_CHECK(user_id != NULL);
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 1);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(session), user_id);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 0, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.type, "message");
	TAU_CHECK_STR_EQ(view.id, user_id);
	TAU_CHECK(view.parent_id == NULL);
	TAU_CHECK(view.message != NULL);
	TAU_CHECK_INT_EQ(view.message->role, TAU_AI_ROLE_USER);
	TAU_CHECK_INT_EQ(view.message->content_len, 1);
	TAU_CHECK_STR_EQ(view.message->content[0].text, "hello");
	TAU_CHECK(tau_fs_exists(path.data));
	TAU_CHECK(file_contains(path.data, "\"role\":\"user\""));
	TAU_CHECK(file_contains(path.data, "\"hello\""));

	tau_ai_message_init(&assistant, TAU_AI_ROLE_ASSISTANT, 2000);
	content = tau_ai_message_add(&assistant, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "hi", 2, &err), TAU_OK);
	content = tau_ai_message_add(&assistant, TAU_AI_CONTENT_THINKING, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_thinking(content, "why", 3, "sig", &err), TAU_OK);
	content = tau_ai_message_add(&assistant, TAU_AI_CONTENT_TOOL_CALL, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_tool_call(content, "call1|fc_1", "read",
												  "{\"path\":\"a.txt\"}", &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_ai_message_set_meta(&assistant, "faux", "faux", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_ai_message_set_response_id(&assistant, "resp1", &err), TAU_OK);
	assistant.stop_reason = TAU_AI_STOP_TOOL_USE;
	assistant.usage.input = 10;
	assistant.usage.output = 5;
	assistant.usage.cache_read = 2;
	assistant.usage.cache_write = 3;
	assistant.usage.cost_input = 0.1;
	assistant.usage.cost_output = 0.2;
	assistant.usage.cost_total = 0.3;
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &assistant, &assistant_id, &err),
					 TAU_OK);
	TAU_CHECK(assistant_id != NULL);
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 2);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(session), assistant_id);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 1, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.parent_id, user_id);
	TAU_CHECK_INT_EQ(view.message->content_len, 3);
	TAU_CHECK_INT_EQ(view.message->content[0].type, TAU_AI_CONTENT_TEXT);
	TAU_CHECK_INT_EQ(view.message->content[1].type, TAU_AI_CONTENT_THINKING);
	TAU_CHECK_STR_EQ(view.message->content[1].signature, "sig");
	TAU_CHECK_INT_EQ(view.message->content[2].type, TAU_AI_CONTENT_TOOL_CALL);
	TAU_CHECK_STR_EQ(view.message->content[2].tool_name, "read");
	TAU_CHECK_STR_EQ(view.message->content[2].arguments_json, "{\"path\":\"a.txt\"}");

	TAU_CHECK_INT_EQ(tau_session_append_model_change(session, "faux", "faux", &model_id, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_append_thinking_level_change(session, "high", &thinking_id,
															 &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 4);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 2, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.type, "model_change");
	TAU_CHECK_STR_EQ(view.parent_id, assistant_id);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 3, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.type, "thinking_level_change");
	TAU_CHECK_STR_EQ(view.parent_id, model_id);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(session), thinking_id);

	TAU_CHECK_INT_EQ(tau_session_write(session, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_OK);
	TAU_CHECK(loaded != NULL);
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 4);
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 0, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.id, user_id);
	TAU_CHECK_STR_EQ(view.message->content[0].text, "hello");
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 1, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.id, assistant_id);
	TAU_CHECK_STR_EQ(view.parent_id, user_id);
	TAU_CHECK_INT_EQ(view.message->content_len, 3);
	TAU_CHECK_STR_EQ(view.message->content[1].signature, "sig");
	TAU_CHECK_STR_EQ(view.message->content[2].tool_call_id, "call1|fc_1");
	TAU_CHECK_INT_EQ(view.message->stop_reason, TAU_AI_STOP_TOOL_USE);
	TAU_CHECK_STR_EQ(view.message->provider, "faux");
	TAU_CHECK_STR_EQ(view.message->model, "faux");
	TAU_CHECK_STR_EQ(view.message->response_id, "resp1");
	TAU_CHECK_INT_EQ(view.message->usage.input, 10);
	TAU_CHECK_INT_EQ(view.message->usage.output, 5);
	TAU_CHECK_INT_EQ(view.message->usage.cache_read, 2);
	TAU_CHECK_INT_EQ(view.message->usage.cache_write, 3);
	TAU_CHECK_STR_EQ(view.message->content[2].arguments_json, "{\"path\":\"a.txt\"}");

	tau_ai_message_init(&empty, TAU_AI_ROLE_ASSISTANT, 0);
	tau_ai_message_free(&empty);
	tau_ai_message_free(&assistant);
	tau_ai_message_free(&user);
	tau_session_free(loaded);
	tau_session_free(session);
	free(thinking_id);
	free(model_id);
	free(assistant_id);
	free(user_id);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&path);
	tau_str_free(&dir);
}

static void test_tool_result_roundtrip(void) {
	tau_str dir;
	tau_str path;
	tau_session *session = NULL;
	tau_session *loaded = NULL;
	tau_session_entry_view view;
	tau_ai_message message;
	tau_ai_content *content;
	tau_err err;
	unsigned char image[] = {1, 2, 3, 4};

	tau_str_init(&dir);
	tau_str_init(&path);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "tool.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir.data, path.data, &session, &err), TAU_OK);

	tau_ai_message_init(&message, TAU_AI_ROLE_TOOL_RESULT, 3000);
	content = tau_ai_message_add(&message, TAU_AI_CONTENT_TOOL_RESULT, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_tool_result(content, "call1", "read", "result", 6,
													false, &err),
					 TAU_OK);
	content = tau_ai_content_add_part(content, TAU_AI_CONTENT_IMAGE, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_image(content, "image/png", image, sizeof(image), &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, NULL, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_write(session, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 0, &view), TAU_OK);
	TAU_CHECK(view.message != NULL);
	TAU_CHECK_INT_EQ(view.message->role, TAU_AI_ROLE_TOOL_RESULT);
	TAU_CHECK_INT_EQ(view.message->content_len, 1);
	TAU_CHECK_INT_EQ(view.message->content[0].type, TAU_AI_CONTENT_TOOL_RESULT);
	TAU_CHECK_STR_EQ(view.message->content[0].tool_call_id, "call1");
	TAU_CHECK_STR_EQ(view.message->content[0].tool_name, "read");
	TAU_CHECK_STR_EQ(view.message->content[0].text, "result");
	TAU_CHECK_INT_EQ(view.message->content[0].is_error, false);
	TAU_CHECK_INT_EQ(view.message->content[0].part_len, 1);
	TAU_CHECK_INT_EQ(view.message->content[0].parts[0].type, TAU_AI_CONTENT_IMAGE);
	TAU_CHECK_STR_EQ(view.message->content[0].parts[0].mime_type, "image/png");
	TAU_CHECK_INT_EQ(view.message->content[0].parts[0].data_len, sizeof(image));
	TAU_CHECK_MEM_EQ(view.message->content[0].parts[0].data, image, sizeof(image));

	tau_ai_message_free(&message);
	tau_session_free(loaded);
	tau_session_free(session);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&path);
	tau_str_free(&dir);
}

static void test_migration_v1(void) {
	tau_str dir;
	tau_str path;
	tau_str header;
	tau_session *loaded = NULL;
	tau_session_entry_view view;
	tau_ai_message *active = NULL;
	size_t active_len = 0;
	tau_err err;
	char *ids[4] = {NULL, NULL, NULL, NULL};
	char needle[128];
	const char *v1 =
		"{\"type\":\"session\",\"id\":\"v1-session\","
		"\"timestamp\":\"2026-01-01T00:00:00.000Z\",\"cwd\":\"/tmp\"}\n"
		"{\"type\":\"message\",\"timestamp\":\"2026-01-01T00:00:01.000Z\","
		"\"message\":{\"role\":\"user\",\"content\":\"hello\",\"timestamp\":1}}\n"
		"{\"type\":\"message\",\"timestamp\":\"2026-01-01T00:00:02.000Z\","
		"\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\","
		"\"text\":\"hi\"}],\"provider\":\"faux\",\"model\":\"faux\","
		"\"stopReason\":\"stop\",\"timestamp\":2}}\n"
		"{\"type\":\"compaction\",\"timestamp\":\"2026-01-01T00:00:03.000Z\","
		"\"summary\":\"summary\",\"firstKeptEntryIndex\":2,\"tokensBefore\":10}\n"
		"{\"type\":\"message\",\"timestamp\":\"2026-01-01T00:00:04.000Z\","
		"\"message\":{\"role\":\"hookMessage\",\"content\":\"hook\",\"timestamp\":3}}\n";

	tau_str_init(&dir);
	tau_str_init(&path);
	tau_str_init(&header);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "v1.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_write_file(path.data, v1, strlen(v1), &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_OK);
	TAU_CHECK(loaded != NULL);
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 4);
	TAU_CHECK_INT_EQ(tau_session_header_json(loaded, &header, &err), TAU_OK);
	TAU_CHECK(strstr(header.data, "\"version\":3") != NULL);

	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 0, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.type, "message");
	TAU_CHECK_INT_EQ(strlen(view.id), 8);
	TAU_CHECK(view.parent_id == NULL);
	ids[0] = strdup(view.id);
	TAU_CHECK(ids[0] != NULL);
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 1, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.parent_id, ids[0]);
	ids[1] = strdup(view.id);
	TAU_CHECK(ids[1] != NULL);
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 2, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.type, "compaction");
	TAU_CHECK_STR_EQ(view.parent_id, ids[1]);
	ids[2] = strdup(view.id);
	TAU_CHECK(ids[2] != NULL);
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 3, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.parent_id, ids[2]);
	TAU_CHECK_INT_EQ(view.message->role, TAU_AI_ROLE_USER);
	TAU_CHECK_STR_EQ(view.message->content[0].text, "hook");
	ids[3] = strdup(view.id);
	TAU_CHECK(ids[3] != NULL);

	TAU_CHECK_INT_EQ(tau_session_active_messages(loaded, &active, &active_len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_len, 3);
	TAU_CHECK_INT_EQ(active[0].role, TAU_AI_ROLE_USER);
	TAU_CHECK(strstr(active[0].content[0].text, "<summary>\nsummary\n</summary>") != NULL);
	TAU_CHECK_STR_EQ(active[1].content[0].text, "hi");
	TAU_CHECK_STR_EQ(active[2].content[0].text, "hook");
	tau_session_active_messages_free(active, active_len);

	snprintf(needle, sizeof(needle), "\"firstKeptEntryId\":\"%s\"", ids[1]);
	TAU_CHECK(file_contains(path.data, needle));
	TAU_CHECK(!file_contains(path.data, "firstKeptEntryIndex"));
	TAU_CHECK(file_contains(path.data, "\"role\":\"custom\""));
	TAU_CHECK(!file_contains(path.data, "hookMessage"));

	tau_session_free(loaded);
	loaded = NULL;
	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 4);
	tau_session_free(loaded);

	free(ids[0]);
	free(ids[1]);
	free(ids[2]);
	free(ids[3]);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&header);
	tau_str_free(&path);
	tau_str_free(&dir);
}

static void test_migration_v2(void) {
	tau_str dir;
	tau_str path;
	tau_session *loaded = NULL;
	tau_session_entry_view view;
	tau_err err;
	const char *v2 =
		"{\"type\":\"session\",\"version\":2,\"id\":\"v2-session\","
		"\"timestamp\":\"2026-01-01T00:00:00.000Z\",\"cwd\":\"/tmp\"}\n"
		"{\"type\":\"message\",\"id\":\"a\",\"parentId\":null,"
		"\"timestamp\":\"2026-01-01T00:00:01.000Z\","
		"\"message\":{\"role\":\"hookMessage\",\"content\":\"hook\",\"timestamp\":1}}\n"
		"{\"type\":\"message\",\"id\":\"b\",\"parentId\":\"a\","
		"\"timestamp\":\"2026-01-01T00:00:02.000Z\","
		"\"message\":{\"role\":\"user\",\"content\":\"next\",\"timestamp\":2}}\n";

	tau_str_init(&dir);
	tau_str_init(&path);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "v2.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_write_file(path.data, v2, strlen(v2), &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_OK);
	TAU_CHECK(loaded != NULL);
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 2);
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 0, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.id, "a");
	TAU_CHECK(view.parent_id == NULL);
	TAU_CHECK_INT_EQ(view.message->role, TAU_AI_ROLE_USER);
	TAU_CHECK_STR_EQ(view.message->content[0].text, "hook");
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 1, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.id, "b");
	TAU_CHECK_STR_EQ(view.parent_id, "a");
	TAU_CHECK(file_contains(path.data, "\"version\":3"));
	TAU_CHECK(file_contains(path.data, "\"role\":\"custom\""));
	TAU_CHECK(!file_contains(path.data, "hookMessage"));

	tau_session_free(loaded);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&path);
	tau_str_free(&dir);
}

static void test_malformed_input(void) {
	tau_str dir;
	tau_str path;
	tau_str bad;
	tau_session *session = NULL;
	tau_session *loaded = NULL;
	tau_session_entry_view view;
	tau_ai_message message;
	tau_ai_content *content;
	tau_err err;
	const char *no_header = "{\"type\":\"message\"}\n";
	const char *v4_header = "{\"type\":\"session\",\"version\":4,\"id\":\"s\","
						 "\"timestamp\":\"2026-01-01T00:00:00.000Z\","
						 "\"cwd\":\"/tmp\"}\n";

	tau_str_init(&dir);
	tau_str_init(&path);
	tau_str_init(&bad);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "bad.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_write_file(path.data, no_header, strlen(no_header), &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_ERR_PARSE);
	TAU_CHECK(loaded == NULL);

	TAU_CHECK_INT_EQ(tau_fs_write_file(path.data, v4_header, strlen(v4_header), &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_ERR_UNSUPPORTED);
	TAU_CHECK(loaded == NULL);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);

	TAU_CHECK_INT_EQ(tau_session_new(dir.data, path.data, &session, &err), TAU_OK);
	tau_ai_message_init(&message, TAU_AI_ROLE_USER, 1);
	content = tau_ai_message_add(&message, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "kept", 4, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, NULL, &err), TAU_OK);
	tau_session_free(session);
	TAU_CHECK_INT_EQ(tau_fs_append_file(path.data, "not json\n", 9, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 1);
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 0, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.message->content[0].text, "kept");
	tau_session_free(loaded);
	tau_ai_message_free(&message);

	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&bad);
	tau_str_free(&path);
	tau_str_free(&dir);
}

static void test_persist_failure_is_safe(void) {
	tau_str dir;
	tau_str path;
	tau_session *session = NULL;
	tau_ai_message message;
	tau_ai_content *content;
	tau_err err;

	tau_str_init(&dir);
	tau_str_init(&path);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "existing.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_write_file(path.data, "occupied\n", 9, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir.data, path.data, &session, &err), TAU_OK);
	tau_ai_message_init(&message, TAU_AI_ROLE_USER, 1);
	content = tau_ai_message_add(&message, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "x", 1, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, NULL, &err), TAU_ERR_IO);
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 1);
	tau_session_free(session);
	tau_ai_message_free(&message);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&path);
	tau_str_free(&dir);
}

static void test_branching(void) {
	tau_str dir;
	tau_str path;
	tau_session *session = NULL;
	tau_session *loaded = NULL;
	tau_session_entry_view view;
	tau_ai_message message;
	tau_err err;
	char *user_id = NULL;
	char *assistant_id = NULL;
	char *branch_id = NULL;

	tau_str_init(&dir);
	tau_str_init(&path);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "branch.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir.data, path.data, &session, &err), TAU_OK);

	init_text_message(&message, TAU_AI_ROLE_USER, 1, "question");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &user_id, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 2, "first answer");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &assistant_id, &err),
					 TAU_OK);
	tau_ai_message_free(&message);

	TAU_CHECK_INT_EQ(tau_session_branch(session, user_id, &err), TAU_OK);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(session), user_id);
	TAU_CHECK_INT_EQ(tau_session_branch(session, "missing", &err), TAU_ERR_INVALID);

	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 3, "second answer");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &branch_id, &err), TAU_OK);
	tau_ai_message_free(&message);
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 3);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 2, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.parent_id, user_id);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(session), branch_id);
	{
		tau_ai_message *active = NULL;
		size_t active_len = 0;

		TAU_CHECK_INT_EQ(tau_session_active_messages(session, &active, &active_len, &err),
						 TAU_OK);
		TAU_CHECK_INT_EQ(active_len, 2);
		TAU_CHECK_STR_EQ(active[0].content[0].text, "question");
		TAU_CHECK_STR_EQ(active[1].content[0].text, "second answer");
		tau_session_active_messages_free(active, active_len);
	}

	TAU_CHECK_INT_EQ(tau_session_write(session, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 3);
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 1, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.parent_id, user_id);
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 2, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.parent_id, user_id);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(loaded), branch_id);
	{
		tau_ai_message *active = NULL;
		size_t active_len = 0;

		TAU_CHECK_INT_EQ(tau_session_active_messages(loaded, &active, &active_len, &err),
						 TAU_OK);
		TAU_CHECK_INT_EQ(active_len, 2);
		TAU_CHECK_STR_EQ(active[1].content[0].text, "second answer");
		tau_session_active_messages_free(active, active_len);
	}

	tau_session_free(loaded);
	tau_session_free(session);
	free(branch_id);
	free(assistant_id);
	free(user_id);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&path);
	tau_str_free(&dir);
}

static void test_fork(void) {
	tau_str dir;
	tau_str source_path;
	tau_str fork_path;
	tau_str header;
	tau_session *source = NULL;
	tau_session *forked = NULL;
	tau_session *loaded = NULL;
	tau_session_entry_view view;
	tau_ai_message message;
	tau_err err;
	char *user_id = NULL;
	char *assistant_id = NULL;
	char *fork_user_id = NULL;

	tau_str_init(&dir);
	tau_str_init(&source_path);
	tau_str_init(&fork_path);
	tau_str_init(&header);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&source_path, dir.data, "source.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&fork_path, dir.data, "fork.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir.data, source_path.data, &source, &err), TAU_OK);
	init_text_message(&message, TAU_AI_ROLE_USER, 1, "source question");
	TAU_CHECK_INT_EQ(tau_session_append_message(source, &message, &user_id, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 2, "source answer");
	TAU_CHECK_INT_EQ(tau_session_append_message(source, &message, &assistant_id, &err), TAU_OK);
	tau_ai_message_free(&message);
	TAU_CHECK_INT_EQ(tau_session_branch(source, user_id, &err), TAU_OK);

	TAU_CHECK_INT_EQ(tau_session_fork(source, dir.data, fork_path.data, &forked, &err), TAU_OK);
	TAU_CHECK(forked != NULL);
	TAU_CHECK(strcmp(tau_session_id(source), tau_session_id(forked)) != 0);
	TAU_CHECK_STR_EQ(tau_session_path(forked), fork_path.data);
	TAU_CHECK_STR_EQ(tau_session_cwd(forked), dir.data);
	TAU_CHECK_INT_EQ(tau_session_entry_count(forked), 2);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(forked), user_id);
	TAU_CHECK_INT_EQ(tau_session_entry_at(forked, 0, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.message->content[0].text, "source question");
	TAU_CHECK_INT_EQ(tau_session_entry_at(forked, 1, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.message->content[0].text, "source answer");
	{
		tau_ai_message *active = NULL;
		size_t active_len = 0;

		TAU_CHECK_INT_EQ(tau_session_active_messages(forked, &active, &active_len, &err),
						 TAU_OK);
		TAU_CHECK_INT_EQ(active_len, 1);
		TAU_CHECK_STR_EQ(active[0].content[0].text, "source question");
		tau_session_active_messages_free(active, active_len);
	}
	TAU_CHECK_INT_EQ(tau_session_header_json(forked, &header, &err), TAU_OK);
	TAU_CHECK(strstr(header.data, "\"parentSession\":\"") != NULL);
	TAU_CHECK(strstr(header.data, source_path.data) != NULL);

	init_text_message(&message, TAU_AI_ROLE_USER, 3, "fork question");
	TAU_CHECK_INT_EQ(tau_session_append_message(forked, &message, &fork_user_id, &err), TAU_OK);
	tau_ai_message_free(&message);
	TAU_CHECK_INT_EQ(tau_session_entry_count(forked), 3);
	TAU_CHECK_INT_EQ(tau_session_entry_at(forked, 2, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.parent_id, user_id);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(forked), fork_user_id);

	TAU_CHECK_INT_EQ(tau_session_fork(source, dir.data, fork_path.data, &loaded, &err), TAU_ERR_IO);
	TAU_CHECK(loaded == NULL);
	TAU_CHECK_INT_EQ(tau_session_open(fork_path.data, &loaded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 3);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(loaded), fork_user_id);

	tau_session_free(loaded);
	tau_session_free(forked);
	tau_session_free(source);
	free(fork_user_id);
	free(assistant_id);
	free(user_id);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(fork_path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(source_path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&header);
	tau_str_free(&fork_path);
	tau_str_free(&source_path);
	tau_str_free(&dir);
}

static void test_create_branched(void) {
	tau_str dir;
	tau_str source_path;
	tau_str branch_path;
	tau_str other_path;
	tau_str header;
	tau_session *source = NULL;
	tau_session *branch = NULL;
	tau_session *other = NULL;
	tau_session *loaded = NULL;
	tau_session_entry_view view;
	tau_ai_message message;
	tau_ai_message *active = NULL;
	size_t active_len = 0;
	tau_err err;
	char *q1 = NULL;
	char *a1 = NULL;
	char *q2 = NULL;
	char *a2 = NULL;

	tau_str_init(&dir);
	tau_str_init(&source_path);
	tau_str_init(&branch_path);
	tau_str_init(&other_path);
	tau_str_init(&header);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&source_path, dir.data, "source.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&branch_path, dir.data, "branch.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&other_path, dir.data, "other.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir.data, source_path.data, &source, &err), TAU_OK);

	init_text_message(&message, TAU_AI_ROLE_USER, 1, "question");
	TAU_CHECK_INT_EQ(tau_session_append_message(source, &message, &q1, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 2, "first answer");
	TAU_CHECK_INT_EQ(tau_session_append_message(source, &message, &a1, &err), TAU_OK);
	tau_ai_message_free(&message);
	TAU_CHECK_INT_EQ(tau_session_branch(source, q1, &err), TAU_OK);
	init_text_message(&message, TAU_AI_ROLE_USER, 3, "second question");
	TAU_CHECK_INT_EQ(tau_session_append_message(source, &message, &q2, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 4, "second answer");
	TAU_CHECK_INT_EQ(tau_session_append_message(source, &message, &a2, &err), TAU_OK);
	tau_ai_message_free(&message);
	TAU_CHECK_INT_EQ(tau_session_entry_count(source), 4);

	TAU_CHECK_INT_EQ(tau_session_create_branched(source, a2, NULL, branch_path.data, &branch,
												 &err),
					 TAU_OK);
	TAU_CHECK(branch != NULL);
	TAU_CHECK(strcmp(tau_session_id(source), tau_session_id(branch)) != 0);
	TAU_CHECK_STR_EQ(tau_session_path(branch), branch_path.data);
	TAU_CHECK_STR_EQ(tau_session_cwd(branch), dir.data);
	TAU_CHECK_INT_EQ(tau_session_entry_count(branch), 3);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(branch), a2);
	TAU_CHECK_INT_EQ(tau_session_entry_at(branch, 0, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.id, q1);
	TAU_CHECK(view.parent_id == NULL);
	TAU_CHECK_INT_EQ(tau_session_entry_at(branch, 1, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.id, q2);
	TAU_CHECK_STR_EQ(view.parent_id, q1);
	TAU_CHECK_INT_EQ(tau_session_entry_at(branch, 2, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.id, a2);
	TAU_CHECK_STR_EQ(view.parent_id, q2);
	TAU_CHECK_INT_EQ(tau_session_active_messages(branch, &active, &active_len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_len, 3);
	TAU_CHECK_STR_EQ(active[0].content[0].text, "question");
	TAU_CHECK_STR_EQ(active[1].content[0].text, "second question");
	TAU_CHECK_STR_EQ(active[2].content[0].text, "second answer");
	tau_session_active_messages_free(active, active_len);
	active = NULL;
	TAU_CHECK_INT_EQ(tau_session_header_json(branch, &header, &err), TAU_OK);
	TAU_CHECK(strstr(header.data, "\"parentSession\":\"") != NULL);
	TAU_CHECK(strstr(header.data, source_path.data) != NULL);
	TAU_CHECK_INT_EQ(tau_session_entry_count(source), 4);
	TAU_CHECK_INT_EQ(tau_session_create_branched(source, a2, dir.data, branch_path.data,
												 &loaded, &err),
					 TAU_ERR_IO);
	TAU_CHECK(loaded == NULL);
	TAU_CHECK_INT_EQ(tau_session_create_branched(source, "missing", dir.data, other_path.data,
												 &loaded, &err),
					 TAU_ERR_INVALID);
	TAU_CHECK(loaded == NULL);

	TAU_CHECK_INT_EQ(tau_session_branch(source, a1, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_create_branched(source, NULL, dir.data, other_path.data,
												 &other, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(other), 2);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(other), a1);
	TAU_CHECK_INT_EQ(tau_session_active_messages(other, &active, &active_len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_len, 2);
	TAU_CHECK_STR_EQ(active[0].content[0].text, "question");
	TAU_CHECK_STR_EQ(active[1].content[0].text, "first answer");
	tau_session_active_messages_free(active, active_len);
	active = NULL;

	TAU_CHECK_INT_EQ(tau_session_open(branch_path.data, &loaded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 3);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(loaded), a2);

	tau_session_free(loaded);
	tau_session_free(other);
	tau_session_free(branch);
	tau_session_free(source);
	free(a2);
	free(q2);
	free(a1);
	free(q1);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(other_path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(branch_path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(source_path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&header);
	tau_str_free(&other_path);
	tau_str_free(&branch_path);
	tau_str_free(&source_path);
	tau_str_free(&dir);
}

static void test_session_storage(void) {
	tau_str dir;
	tau_str default_dir;
	tau_str path;
	tau_str recent;
	tau_str parent;
	tau_str grand;
	tau_session *session = NULL;
	tau_session *invalid = NULL;
	tau_ai_message message;
	tau_err err;
	bool found = false;
	char *old_agent = NULL;
	char *old_sessions = NULL;
	char *old_pi_sessions = NULL;
	const char *value;

	value = getenv("TAU_CODING_AGENT_DIR");
	old_agent = value != NULL ? strdup(value) : NULL;
	value = getenv("TAU_CODING_AGENT_SESSION_DIR");
	old_sessions = value != NULL ? strdup(value) : NULL;
	value = getenv("PI_CODING_AGENT_SESSION_DIR");
	old_pi_sessions = value != NULL ? strdup(value) : NULL;
	tau_str_init(&dir);
	tau_str_init(&default_dir);
	tau_str_init(&path);
	tau_str_init(&recent);
	tau_str_init(&parent);
	tau_str_init(&grand);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(setenv("TAU_CODING_AGENT_DIR", dir.data, 1), 0);
	TAU_CHECK_INT_EQ(unsetenv("TAU_CODING_AGENT_SESSION_DIR"), 0);
	TAU_CHECK_INT_EQ(unsetenv("PI_CODING_AGENT_SESSION_DIR"), 0);

	TAU_CHECK_INT_EQ(tau_session_default_dir(dir.data, &default_dir, &err), TAU_OK);
	TAU_CHECK(strstr(default_dir.data, "/sessions/--") != NULL);
	TAU_CHECK(strcmp(default_dir.data + strlen(default_dir.data) - 2, "--") == 0);
	TAU_CHECK_INT_EQ(tau_session_default_path(default_dir.data, "test-id", &path, &err), TAU_OK);
	TAU_CHECK(strstr(path.data, "_test-id.jsonl") != NULL);
	TAU_CHECK_INT_EQ(tau_session_new_with_id(dir.data, path.data, "test-id", &session, &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(tau_session_id(session), "test-id");
	init_text_message(&message, TAU_AI_ROLE_USER, 1, "stored");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, NULL, &err), TAU_OK);
	tau_ai_message_free(&message);

	TAU_CHECK_INT_EQ(tau_session_find_id(default_dir.data, "test-id", &recent, &found, &err),
					 TAU_OK);
	TAU_CHECK(found);
	TAU_CHECK_STR_EQ(recent.data, path.data);
	TAU_CHECK_INT_EQ(tau_session_find_recent(default_dir.data, dir.data, &recent, &found, &err),
					 TAU_OK);
	TAU_CHECK(found);
	TAU_CHECK_STR_EQ(recent.data, path.data);
	TAU_CHECK_INT_EQ(tau_session_find_recent(default_dir.data, "/nonexistent", &recent, &found,
											 &err),
					 TAU_OK);
	TAU_CHECK(!found);
	TAU_CHECK_INT_EQ(tau_session_new_with_id(dir.data, path.data, "bad/id", &invalid, &err),
					 TAU_ERR_INVALID);
	TAU_CHECK(invalid == NULL);

	tau_session_free(session);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_dirname(path.data, &parent, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(parent.data), 0);
	TAU_CHECK_INT_EQ(tau_path_dirname(parent.data, &grand, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(grand.data), 0);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);

	if (old_agent != NULL) {
		TAU_CHECK_INT_EQ(setenv("TAU_CODING_AGENT_DIR", old_agent, 1), 0);
	} else {
		TAU_CHECK_INT_EQ(unsetenv("TAU_CODING_AGENT_DIR"), 0);
	}
	if (old_sessions != NULL) {
		TAU_CHECK_INT_EQ(setenv("TAU_CODING_AGENT_SESSION_DIR", old_sessions, 1), 0);
	} else {
		TAU_CHECK_INT_EQ(unsetenv("TAU_CODING_AGENT_SESSION_DIR"), 0);
	}
	if (old_pi_sessions != NULL) {
		TAU_CHECK_INT_EQ(setenv("PI_CODING_AGENT_SESSION_DIR", old_pi_sessions, 1), 0);
	} else {
		TAU_CHECK_INT_EQ(unsetenv("PI_CODING_AGENT_SESSION_DIR"), 0);
	}
	free(old_pi_sessions);
	free(old_sessions);
	free(old_agent);
	tau_str_free(&grand);
	tau_str_free(&parent);
	tau_str_free(&recent);
	tau_str_free(&path);
	tau_str_free(&default_dir);
	tau_str_free(&dir);
}

static void test_compaction_entry(void) {
	tau_str dir;
	tau_str path;
	tau_str raw;
	tau_session *session = NULL;
	tau_session *loaded = NULL;
	tau_session_entry_view view;
	tau_ai_message message;
	tau_ai_message *active = NULL;
	size_t active_len = 0;
	size_t active_count = 0;
	tau_err err;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	char *user1 = NULL;
	char *assistant1 = NULL;
	char *user2 = NULL;
	char *assistant2 = NULL;
	char *user3 = NULL;
	char *assistant3 = NULL;

	tau_str_init(&dir);
	tau_str_init(&path);
	tau_str_init(&raw);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "compact.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir.data, path.data, &session, &err), TAU_OK);

	init_text_message(&message, TAU_AI_ROLE_USER, 1, "first question");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &user1, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 2, "first answer");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &assistant1, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_USER, 3, "second question");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &user2, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 4, "second answer");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &assistant2, &err), TAU_OK);
	tau_ai_message_free(&message);
	TAU_CHECK_INT_EQ(tau_session_append_compaction(session, "checkpoint", user2, 123, NULL, NULL,
											 &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 5);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 4, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.type, "compaction");
	TAU_CHECK_STR_EQ(view.summary, "checkpoint");
	TAU_CHECK_STR_EQ(view.first_kept_entry_id, user2);
	TAU_CHECK_INT_EQ(view.tokens_before, 123);

	TAU_CHECK_INT_EQ(tau_session_active_messages(session, &active, &active_len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_len, 3);
	TAU_CHECK_INT_EQ(active[0].role, TAU_AI_ROLE_USER);
	TAU_CHECK(strstr(active[0].content[0].text, "checkpoint") != NULL);
	TAU_CHECK_STR_EQ(active[1].content[0].text, "second question");
	TAU_CHECK_STR_EQ(active[2].content[0].text, "second answer");
	tau_session_active_messages_free(active, active_len);
	active = NULL;
	TAU_CHECK_INT_EQ(tau_session_active_message_count(session, &active_count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_count, 3);
	TAU_CHECK_INT_EQ(tau_session_active_messages_json(session, &raw, &err), TAU_OK);
	doc = yyjson_read(raw.data, raw.len, 0);
	TAU_CHECK(doc != NULL);
	if (doc != NULL) {
		root = yyjson_doc_get_root(doc);
		TAU_CHECK(yyjson_is_arr(root));
		TAU_CHECK_INT_EQ((int)yyjson_arr_size(root), 3);
		TAU_CHECK_STR_EQ(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(root, 0), "role")),
						 "compactionSummary");
		TAU_CHECK_STR_EQ(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(root, 0), "summary")),
						 "checkpoint");
		TAU_CHECK_INT_EQ(yyjson_get_sint(
							 yyjson_obj_get(yyjson_arr_get(root, 0), "tokensBefore")),
						 123);
		yyjson_doc_free(doc);
	}

	init_text_message(&message, TAU_AI_ROLE_USER, 5, "third question");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &user3, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 6, "third answer");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &assistant3, &err), TAU_OK);
	tau_ai_message_free(&message);
	TAU_CHECK_INT_EQ(tau_session_active_messages(session, &active, &active_len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_len, 5);
	TAU_CHECK(strstr(active[0].content[0].text, "checkpoint") != NULL);
	TAU_CHECK_STR_EQ(active[1].content[0].text, "second question");
	TAU_CHECK_STR_EQ(active[2].content[0].text, "second answer");
	TAU_CHECK_STR_EQ(active[3].content[0].text, "third question");
	TAU_CHECK_STR_EQ(active[4].content[0].text, "third answer");
	tau_session_active_messages_free(active, active_len);
	active = NULL;
	TAU_CHECK_INT_EQ(tau_session_active_message_count(session, &active_count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_count, 5);

	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 7);
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 4, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.summary, "checkpoint");
	TAU_CHECK_STR_EQ(view.first_kept_entry_id, user2);
	TAU_CHECK_INT_EQ(view.tokens_before, 123);
	TAU_CHECK_INT_EQ(tau_session_active_messages(loaded, &active, &active_len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_len, 5);
	TAU_CHECK(strstr(active[0].content[0].text, "checkpoint") != NULL);
	tau_session_active_messages_free(active, active_len);
	TAU_CHECK_INT_EQ(tau_session_active_message_count(loaded, &active_count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_count, 5);

	tau_session_free(loaded);
	tau_session_free(session);
	free(user1);
	free(assistant1);
	free(user2);
	free(assistant2);
	free(user3);
	free(assistant3);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&raw);
	tau_str_free(&path);
	tau_str_free(&dir);
}

static void test_in_memory(void) {
	tau_session *session = NULL;
	tau_ai_message message;
	tau_ai_content *content;
	tau_str entry_json;
	tau_err err;

	tau_str_init(&entry_json);
	TAU_CHECK_INT_EQ(tau_session_new("/tmp", NULL, &session, &err), TAU_OK);
	TAU_CHECK(tau_session_path(session) == NULL);
	tau_ai_message_init(&message, TAU_AI_ROLE_USER, 1);
	content = tau_ai_message_add(&message, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "memory", 6, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, NULL, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 1);
	TAU_CHECK_INT_EQ(tau_session_entry_json(session, 0, &entry_json, &err), TAU_OK);
	TAU_CHECK(strstr(entry_json.data, "\"type\":\"message\"") != NULL);
	TAU_CHECK(strstr(entry_json.data, "\"role\":\"user\"") != NULL);
	TAU_CHECK(strstr(entry_json.data, "\"memory\"") != NULL);
	TAU_CHECK_INT_EQ(tau_session_entry_json(session, 1, &entry_json, &err), TAU_ERR_INVALID);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_session_flush(session, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_write(session, &err), TAU_OK);
	tau_str_free(&entry_json);
	tau_ai_message_free(&message);
	tau_session_free(session);
}

static void test_session_info_and_memory_branch(void) {
	tau_str dir;
	tau_str path;
	tau_str parent_path;
	tau_str header;
	tau_session *session = NULL;
	tau_session *loaded = NULL;
	tau_session *forked = NULL;
	tau_session *branch = NULL;
	tau_session *parented = NULL;
	tau_session_entry_view view;
	tau_ai_message message;
	tau_err err;
	char *info1 = NULL;
	char *info2 = NULL;
	char *info3 = NULL;
	char *info4 = NULL;
	char *user_id = NULL;
	char *assistant_id = NULL;

	tau_str_init(&dir);
	tau_str_init(&path);
	tau_str_init(&parent_path);
	tau_str_init(&header);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "info.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&parent_path, dir.data, "parent.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir.data, path.data, &session, &err), TAU_OK);
	TAU_CHECK(tau_session_name(session) == NULL);

	TAU_CHECK_INT_EQ(tau_session_append_session_info(session, "  First Name  ", &info1, &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(tau_session_name(session), "First Name");
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 1);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 0, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.type, "session_info");
	TAU_CHECK_STR_EQ(view.id, info1);
	TAU_CHECK(view.parent_id == NULL);

	TAU_CHECK_INT_EQ(tau_session_append_session_info(session, "Line\r\nName", &info2, &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(tau_session_name(session), "Line Name");
	TAU_CHECK_INT_EQ(tau_session_append_session_info(session, "   ", &info3, &err), TAU_OK);
	TAU_CHECK(tau_session_name(session) == NULL);
	TAU_CHECK_INT_EQ(tau_session_append_session_info(session, "Second", &info4, &err), TAU_OK);
	TAU_CHECK_STR_EQ(tau_session_name(session), "Second");
	TAU_CHECK_STR_EQ(tau_session_leaf_id(session), info4);

	TAU_CHECK_INT_EQ(tau_session_flush(session, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_OK);
	TAU_CHECK_STR_EQ(tau_session_name(loaded), "Second");
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 4);

	init_text_message(&message, TAU_AI_ROLE_USER, 1, "question");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &user_id, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 2, "answer");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &assistant_id, &err),
					 TAU_OK);
	tau_ai_message_free(&message);

	TAU_CHECK_INT_EQ(tau_session_fork(session, dir.data, NULL, &forked, &err), TAU_OK);
	TAU_CHECK(tau_session_path(forked) == NULL);
	TAU_CHECK_STR_EQ(tau_session_name(forked), "Second");
	TAU_CHECK_INT_EQ(tau_session_entry_count(forked), 6);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(forked), assistant_id);

	TAU_CHECK_INT_EQ(tau_session_create_branched(session, user_id, dir.data, NULL, &branch,
											 &err),
					 TAU_OK);
	TAU_CHECK(tau_session_path(branch) == NULL);
	TAU_CHECK_STR_EQ(tau_session_name(branch), "Second");
	TAU_CHECK_INT_EQ(tau_session_entry_count(branch), 5);
	TAU_CHECK_STR_EQ(tau_session_leaf_id(branch), user_id);

	tau_session_free(branch);
	branch = NULL;
	TAU_CHECK_INT_EQ(tau_session_create_branched(session, info1, dir.data, NULL, &branch, &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(tau_session_name(branch), "First Name");
	TAU_CHECK_INT_EQ(tau_session_entry_count(branch), 1);

	TAU_CHECK_INT_EQ(tau_session_new(dir.data, parent_path.data, &parented, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_set_parent_session(parented, "/tmp/source.jsonl", &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_header_json(parented, &header, &err), TAU_OK);
	TAU_CHECK(strstr(header.data, "\"parentSession\":\"/tmp/source.jsonl\"") != NULL);
	TAU_CHECK_INT_EQ(tau_session_flush(parented, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_set_parent_session(parented, "other", &err), TAU_ERR_STATE);

	tau_session_free(parented);
	tau_session_free(branch);
	tau_session_free(forked);
	tau_session_free(loaded);
	tau_session_free(session);
	free(assistant_id);
	free(user_id);
	free(info4);
	free(info3);
	free(info2);
	free(info1);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(parent_path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&header);
	tau_str_free(&parent_path);
	tau_str_free(&path);
	tau_str_free(&dir);
}

static void test_bash_execution_entries(void) {
	tau_str dir;
	tau_str path;
	tau_str raw;
	tau_session *session = NULL;
	tau_session *loaded = NULL;
	tau_session_entry_view view;
	tau_bash_execution bash;
	tau_ai_message *active = NULL;
	size_t active_len = 0;
	tau_err err;
	char *first_id = NULL;
	char *second_id = NULL;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	yyjson_val *message;

	tau_str_init(&dir);
	tau_str_init(&path);
	tau_str_init(&raw);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "bash.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir.data, path.data, &session, &err), TAU_OK);
	memset(&bash, 0, sizeof(bash));
	bash.command = "printf hello";
	bash.output = "hello\n";
	bash.exit_code = 2;
	bash.has_exit_code = true;
	bash.truncated = true;
	bash.full_output_path = "/tmp/full.log";
	bash.timestamp_ms = 42;
	TAU_CHECK_INT_EQ(tau_session_append_bash_execution(session, &bash, &first_id, &err),
					 TAU_OK);
	bash.command = "printf hidden";
	bash.output = "hidden\n";
	bash.exit_code = 0;
	bash.has_exit_code = true;
	bash.truncated = false;
	bash.full_output_path = NULL;
	bash.exclude_from_context = true;
	TAU_CHECK_INT_EQ(tau_session_append_bash_execution(session, &bash, &second_id, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 2);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 0, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.type, "message");
	TAU_CHECK(view.message == NULL);
	TAU_CHECK(file_contains(path.data, "\"role\":\"bashExecution\""));
	TAU_CHECK(file_contains(path.data, "\"command\":\"printf hello\""));
	TAU_CHECK(file_contains(path.data, "\"excludeFromContext\":true"));
	TAU_CHECK(file_contains(path.data, "\"fullOutputPath\":\"/tmp/full.log\""));

	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 2);
	TAU_CHECK_INT_EQ(tau_session_active_messages(loaded, &active, &active_len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_len, 1);
	TAU_CHECK_INT_EQ(active[0].role, TAU_AI_ROLE_USER);
	TAU_CHECK(strstr(active[0].content[0].text, "Ran `printf hello`") != NULL);
	TAU_CHECK(strstr(active[0].content[0].text, "hello\n") != NULL);
	TAU_CHECK(strstr(active[0].content[0].text, "Command exited with code 2") != NULL);
	TAU_CHECK(strstr(active[0].content[0].text, "[Output truncated. Full output: /tmp/full.log]") !=
			  NULL);
	TAU_CHECK(strstr(active[0].content[0].text, "hidden") == NULL);
	tau_session_active_messages_free(active, active_len);
	active = NULL;

	TAU_CHECK_INT_EQ(tau_session_active_messages_json(loaded, &raw, &err), TAU_OK);
	doc = yyjson_read(raw.data, raw.len, 0);
	TAU_CHECK(doc != NULL);
	if (doc != NULL) {
		root = yyjson_doc_get_root(doc);
		TAU_CHECK(yyjson_is_arr(root));
		TAU_CHECK_INT_EQ((int)yyjson_arr_size(root), 2);
		message = yyjson_arr_get(root, 0);
		TAU_CHECK_STR_EQ(yyjson_get_str(yyjson_obj_get(message, "role")), "bashExecution");
		TAU_CHECK_STR_EQ(yyjson_get_str(yyjson_obj_get(message, "command")), "printf hello");
		message = yyjson_arr_get(root, 1);
		TAU_CHECK(yyjson_get_bool(yyjson_obj_get(message, "excludeFromContext")));
		yyjson_doc_free(doc);
	}

	tau_session_free(loaded);
	tau_session_free(session);
	free(first_id);
	free(second_id);
	tau_str_free(&raw);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&path);
	tau_str_free(&dir);
}

static void test_custom_and_branch_projection(void) {
	tau_str dir;
	tau_str path;
	tau_str raw;
	tau_session *session = NULL;
	tau_session_entry_view view;
	tau_ai_message *active = NULL;
	size_t active_len = 0;
	size_t active_count = 0;
	tau_err err;
	FILE *file;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	yyjson_val *entry;

	tau_str_init(&dir);
	tau_str_init(&path);
	tau_str_init(&raw);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "custom-branch.jsonl", &err), TAU_OK);
	file = fopen(path.data, "wb");
	TAU_CHECK(file != NULL);
	if (file == NULL) {
		tau_str_free(&path);
		tau_str_free(&dir);
		return;
	}
	fprintf(file,
			"{\"type\":\"session\",\"version\":3,\"id\":\"custom-branch\","
			"\"timestamp\":\"2026-01-01T00:00:00.000Z\",\"cwd\":\"%s\"}\n",
			dir.data);
	fprintf(file,
			"{\"type\":\"message\",\"id\":\"m1\",\"parentId\":null,"
			"\"timestamp\":\"2026-01-01T00:00:01.000Z\",\"message\":{"
			"\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"hello\"}],"
			"\"timestamp\":1767225601000}}\n");
	fprintf(file,
			"{\"type\":\"custom_message\",\"id\":\"c1\",\"parentId\":\"m1\","
			"\"timestamp\":\"2026-01-01T00:00:02.000Z\",\"customType\":\"note\","
			"\"content\":\"custom note\",\"display\":true,"
			"\"details\":{\"source\":\"test\"}}\n");
	fprintf(file,
			"{\"type\":\"branch_summary\",\"id\":\"b1\",\"parentId\":\"c1\","
			"\"timestamp\":\"2026-01-01T00:00:03.000Z\",\"summary\":\"branch summary\","
			"\"fromId\":\"root\",\"details\":{\"kind\":\"fork\"}}\n");
	fprintf(file,
			"{\"type\":\"branch_summary\",\"id\":\"b2\",\"parentId\":\"b1\","
			"\"timestamp\":\"2026-01-01T00:00:04.000Z\",\"fromId\":\"root\"}\n");
	fprintf(file,
			"{\"type\":\"message\",\"id\":\"m2\",\"parentId\":\"b2\","
			"\"timestamp\":\"2026-01-01T00:00:05.000Z\",\"message\":{"
			"\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"done\"}],"
			"\"api\":\"faux\",\"provider\":\"faux\",\"model\":\"faux\","
			"\"usage\":{\"input\":0,\"output\":0,\"cacheRead\":0,\"cacheWrite\":0,"
			"\"cost\":{\"input\":0,\"output\":0,\"cacheRead\":0,\"cacheWrite\":0,\"total\":0}},"
			"\"stopReason\":\"stop\",\"timestamp\":1767225605000}}\n");
	TAU_CHECK_INT_EQ(fclose(file), 0);

	TAU_CHECK_INT_EQ(tau_session_open(path.data, &session, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 5);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 1, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.type, "custom_message");
	TAU_CHECK_STR_EQ(view.custom_type, "note");
	TAU_CHECK_STR_EQ(view.custom_content_json, "\"custom note\"");
	TAU_CHECK(view.custom_display);
	TAU_CHECK_STR_EQ(view.details_json, "{\"source\":\"test\"}");
	TAU_CHECK_INT_EQ(view.timestamp_ms, 1767225602000LL);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 2, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.type, "branch_summary");
	TAU_CHECK_STR_EQ(view.summary, "branch summary");
	TAU_CHECK_STR_EQ(view.branch_from_id, "root");
	TAU_CHECK_STR_EQ(view.details_json, "{\"kind\":\"fork\"}");
	TAU_CHECK_INT_EQ(view.timestamp_ms, 1767225603000LL);

	TAU_CHECK_INT_EQ(tau_session_active_messages(session, &active, &active_len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_len, 4);
	TAU_CHECK_INT_EQ(active[0].role, TAU_AI_ROLE_USER);
	TAU_CHECK_STR_EQ(active[0].content[0].text, "hello");
	TAU_CHECK_INT_EQ(active[1].role, TAU_AI_ROLE_USER);
	TAU_CHECK_STR_EQ(active[1].content[0].text, "custom note");
	TAU_CHECK_INT_EQ(active[2].role, TAU_AI_ROLE_USER);
	TAU_CHECK(strstr(active[2].content[0].text,
					 "The following is a summary of a branch that this conversation came back "
					 "from:") != NULL);
	TAU_CHECK(strstr(active[2].content[0].text, "branch summary") != NULL);
	TAU_CHECK(strstr(active[2].content[0].text, "</summary>") != NULL);
	TAU_CHECK_STR_EQ(active[3].content[0].text, "done");
	tau_session_active_messages_free(active, active_len);
	active = NULL;

	TAU_CHECK_INT_EQ(tau_session_active_message_count(session, &active_count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_count, 4);
	TAU_CHECK_INT_EQ(tau_session_active_messages_json(session, &raw, &err), TAU_OK);
	doc = yyjson_read(raw.data, raw.len, 0);
	TAU_CHECK(doc != NULL);
	if (doc != NULL) {
		root = yyjson_doc_get_root(doc);
		TAU_CHECK(yyjson_is_arr(root));
		TAU_CHECK_INT_EQ((int)yyjson_arr_size(root), 4);
		entry = yyjson_arr_get(root, 1);
		TAU_CHECK_STR_EQ(yyjson_get_str(yyjson_obj_get(entry, "role")), "custom");
		TAU_CHECK_STR_EQ(yyjson_get_str(yyjson_obj_get(entry, "customType")), "note");
		TAU_CHECK_STR_EQ(yyjson_get_str(yyjson_obj_get(entry, "content")), "custom note");
		TAU_CHECK(yyjson_get_bool(yyjson_obj_get(entry, "display")));
		TAU_CHECK_STR_EQ(yyjson_get_str(yyjson_obj_get(
							 yyjson_obj_get(entry, "details"), "source")),
						 "test");
		TAU_CHECK_INT_EQ(yyjson_get_sint(yyjson_obj_get(entry, "timestamp")),
						 1767225602000LL);
		entry = yyjson_arr_get(root, 2);
		TAU_CHECK_STR_EQ(yyjson_get_str(yyjson_obj_get(entry, "role")), "branchSummary");
		TAU_CHECK_STR_EQ(yyjson_get_str(yyjson_obj_get(entry, "summary")), "branch summary");
		TAU_CHECK_STR_EQ(yyjson_get_str(yyjson_obj_get(entry, "fromId")), "root");
		TAU_CHECK_INT_EQ(yyjson_get_sint(yyjson_obj_get(entry, "timestamp")),
						 1767225603000LL);
		yyjson_doc_free(doc);
	}

	tau_session_free(session);
	tau_str_free(&raw);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&path);
	tau_str_free(&dir);
}

int main(void) {
	test_header_and_message_roundtrip();
	test_tool_result_roundtrip();
	test_malformed_input();
	test_migration_v1();
	test_migration_v2();
	test_persist_failure_is_safe();
	test_branching();
	test_fork();
	test_create_branched();
	test_session_storage();
	test_in_memory();
	test_session_info_and_memory_branch();
	test_compaction_entry();
	test_bash_execution_entries();
	test_custom_and_branch_projection();
	TAU_TEST_REPORT("test_session");
}
