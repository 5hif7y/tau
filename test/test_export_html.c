#include "coding/export_html.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char *read_text(const char *path) {
	tau_buf data;
	tau_err err;
	char *text;

	tau_buf_init(&data);
	tau_err_clear(&err);
	if (tau_fs_read_file(path, &data, &err) != TAU_OK) {
		tau_buf_free(&data);
		return NULL;
	}
	text = (char *)malloc(data.len + 1);
	if (text != NULL) {
		memcpy(text, data.data, data.len);
		text[data.len] = '\0';
	}
	tau_buf_free(&data);
	return text;
}

static void append_text_message(tau_session *session, tau_ai_role role, const char *text) {
	tau_ai_message message;
	tau_ai_content *content;
	tau_err err;

	tau_err_clear(&err);
	tau_ai_message_init(&message, role, 1);
	content = tau_ai_message_add(&message, TAU_AI_CONTENT_TEXT, &err);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, text, strlen(text), &err), TAU_OK);
	}
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, NULL, &err), TAU_OK);
	tau_ai_message_free(&message);
}

static void test_export(const char *dir) {
	tau_str session_path;
	tau_str expected;
	tau_session *session = NULL;
	tau_err err;
	char *path = NULL;
	char *text;

	tau_str_init(&session_path);
	tau_str_init(&expected);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_path_join(&session_path, dir, "session.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir, tau_str_cstr(&session_path), &session, &err), TAU_OK);
	append_text_message(session, TAU_AI_ROLE_USER, "hello <world> & \"quotes\"");
	append_text_message(session, TAU_AI_ROLE_ASSISTANT, "hi");
	TAU_CHECK_INT_EQ(tau_session_append_session_info(session, "export test", NULL, &err), TAU_OK);

	TAU_CHECK_INT_EQ(tau_export_html(session, NULL, dir, &path, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&expected, dir, "tau-session-session.html", &err), TAU_OK);
	TAU_CHECK_STR_EQ(path, tau_str_cstr(&expected));
	text = path != NULL ? read_text(path) : NULL;
	TAU_CHECK(text != NULL);
	if (text != NULL) {
		TAU_CHECK(strstr(text, "<title>Tau session ") != NULL);
		TAU_CHECK(strstr(text, "name: export test") != NULL);
		TAU_CHECK(strstr(text, "<article class=\"message user\">") != NULL);
		TAU_CHECK(strstr(text, "hello &lt;world&gt; &amp; &quot;quotes&quot;") != NULL);
		TAU_CHECK(strstr(text, "<article class=\"message assistant\">") != NULL);
		TAU_CHECK(strstr(text, "hi") != NULL);
		free(text);
	}
	free(path);
	path = NULL;

	TAU_CHECK_INT_EQ(tau_export_html(session, "custom.html", dir, &path, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&expected, dir, "custom.html", &err), TAU_OK);
	TAU_CHECK_STR_EQ(path, tau_str_cstr(&expected));
	TAU_CHECK(tau_fs_exists(path));
	free(path);
	path = NULL;

	{
		tau_str absolute;

		tau_str_init(&absolute);
		TAU_CHECK_INT_EQ(tau_path_join(&absolute, dir, "absolute.html", &err), TAU_OK);
		TAU_CHECK_INT_EQ(tau_export_html(session, tau_str_cstr(&absolute), dir, &path, &err),
						 TAU_OK);
		TAU_CHECK_STR_EQ(path, tau_str_cstr(&absolute));
		TAU_CHECK(tau_fs_exists(path));
		free(path);
		path = NULL;
		tau_str_free(&absolute);
	}

	tau_session_free(session);
	tau_str_free(&expected);
	tau_str_free(&session_path);
}

static void test_tool_html(const char *dir) {
	tau_str session_path;
	tau_session *session = NULL;
	tau_ai_message message;
	tau_ai_content *content;
	tau_err err;
	char *path = NULL;
	char *text;

	tau_str_init(&session_path);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_path_join(&session_path, dir, "tools.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir, tau_str_cstr(&session_path), &session, &err), TAU_OK);
	tau_ai_message_init(&message, TAU_AI_ROLE_ASSISTANT, 1);
	content = tau_ai_message_add(&message, TAU_AI_CONTENT_TOOL_CALL, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_tool_call(content, "call1", "bash",
													  "{\"command\":\"echo <x>\"}", &err),
						 TAU_OK);
	}
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, NULL, &err), TAU_OK);
	tau_ai_message_free(&message);

	TAU_CHECK_INT_EQ(tau_export_html(session, "tools.html", dir, &path, &err), TAU_OK);
	text = path != NULL ? read_text(path) : NULL;
	TAU_CHECK(text != NULL);
	if (text != NULL) {
		TAU_CHECK(strstr(text, "Tool: bash") != NULL);
		TAU_CHECK(strstr(text, "echo &lt;x&gt;") != NULL);
		free(text);
	}
	free(path);
	tau_session_free(session);
	tau_str_free(&session_path);
}

static void test_errors(const char *dir) {
	tau_str missing_path;
	tau_session *session = NULL;
	tau_err err;
	char *path = NULL;

	tau_str_init(&missing_path);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_session_new(dir, NULL, &session, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_export_html(session, NULL, dir, &path, &err), TAU_ERR_INVALID);
	TAU_CHECK(path == NULL);
	TAU_CHECK(strstr(err.message, "Cannot export in-memory session") != NULL);
	tau_session_free(session);
	session = NULL;

	TAU_CHECK_INT_EQ(tau_path_join(&missing_path, dir, "missing.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir, tau_str_cstr(&missing_path), &session, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_export_html(session, NULL, dir, &path, &err), TAU_ERR_INVALID);
	TAU_CHECK(path == NULL);
	TAU_CHECK(strstr(err.message, "Nothing to export yet") != NULL);
	tau_session_free(session);
	tau_str_free(&missing_path);
}

int main(void) {
	tau_str dir;
	tau_err err;

	tau_str_init(&dir);
	tau_err_clear(&err);
	if (tau_fs_temp_dir(&dir, &err) != TAU_OK) {
		fprintf(stderr, "test_export_html: failed to create temp dir: %s\n", err.message);
		return 1;
	}
	test_export(dir.data);
	test_tool_html(dir.data);
	test_errors(dir.data);
	{
		tau_str path;

		tau_str_init(&path);
		if (tau_path_join(&path, dir.data, "session.jsonl", &err) == TAU_OK) {
			(void)unlink(path.data);
		}
		tau_str_free(&path);
		tau_str_clear(&path);
		if (tau_path_join(&path, dir.data, "tools.jsonl", &err) == TAU_OK) {
			(void)unlink(path.data);
		}
		tau_str_free(&path);
		tau_str_clear(&path);
		if (tau_path_join(&path, dir.data, "custom.html", &err) == TAU_OK) {
			(void)unlink(path.data);
		}
		tau_str_free(&path);
		tau_str_clear(&path);
		if (tau_path_join(&path, dir.data, "absolute.html", &err) == TAU_OK) {
			(void)unlink(path.data);
		}
		tau_str_free(&path);
		tau_str_clear(&path);
		if (tau_path_join(&path, dir.data, "tools.html", &err) == TAU_OK) {
			(void)unlink(path.data);
		}
		tau_str_free(&path);
		tau_str_clear(&path);
		if (tau_path_join(&path, dir.data, "tau-session-session.html", &err) == TAU_OK) {
			(void)unlink(path.data);
		}
		tau_str_free(&path);
	}
	(void)rmdir(dir.data);
	tau_str_free(&dir);
	TAU_TEST_REPORT("test_export_html");
}
