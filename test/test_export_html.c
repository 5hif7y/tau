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
	append_text_message(session, TAU_AI_ROLE_USER,
						"# Heading\n\n**bold** and `code` and [link](https://example.com)\n\n"
						"- one\n- two\n\n```c\nint x = 1;\n```\n\n> quote");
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
		TAU_CHECK(strstr(text, "<h1>Heading</h1>") != NULL);
		TAU_CHECK(strstr(text, "<strong>bold</strong>") != NULL);
		TAU_CHECK(strstr(text, "<code>code</code>") != NULL);
		TAU_CHECK(strstr(text, "<a href=\"https://example.com\" "
							   "rel=\"noreferrer noopener\">link</a>") != NULL);
		TAU_CHECK(strstr(text, "<ul>") != NULL);
		TAU_CHECK(strstr(text, "<li>one</li>") != NULL);
		TAU_CHECK(strstr(text, "<pre><code class=\"language-c\">int x = 1;") != NULL);
		TAU_CHECK(strstr(text, "<blockquote>") != NULL);
		TAU_CHECK(strstr(text, "id=\"theme-toggle\"") != NULL);
		TAU_CHECK(strstr(text, "prefers-color-scheme") != NULL);
		TAU_CHECK(strstr(text, "localStorage") != NULL);
		TAU_CHECK(strstr(text, "<script src=") == NULL);
		TAU_CHECK(strstr(text, "<link rel=\"stylesheet\"") == NULL);
		TAU_CHECK(strstr(text, "Exported:") != NULL);
		TAU_CHECK(strstr(text, "<span>messages</span><strong>3</strong>") != NULL);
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

static void add_tool_call(tau_ai_message *message, const char *id, const char *name,
						  const char *arguments_json) {
	tau_err err;
	tau_ai_content *content;

	tau_err_clear(&err);
	content = tau_ai_message_add(message, TAU_AI_CONTENT_TOOL_CALL, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_tool_call(content, id, name, arguments_json, &err),
						 TAU_OK);
	}
}

static void test_tool_html(const char *dir) {
	tau_str session_path;
	tau_session *session = NULL;
	tau_ai_message message;
	tau_ai_message result;
	tau_ai_content *content;
	tau_bash_execution bash;
	tau_err err;
	char *path = NULL;
	char *text;

	tau_str_init(&session_path);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_path_join(&session_path, dir, "tools.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir, tau_str_cstr(&session_path), &session, &err), TAU_OK);
	tau_ai_message_init(&message, TAU_AI_ROLE_ASSISTANT, 1);
	add_tool_call(&message, "call1", "bash", "{\"command\":\"echo <x>\"}");
	add_tool_call(&message, "call2", "read", "{\"path\":\"src/main.c\",\"offset\":2,\"limit\":4}");
	add_tool_call(&message, "call3", "write",
				  "{\"path\":\"out.txt\",\"content\":\"written <ok>\"}");
	add_tool_call(&message, "call4", "edit",
				  "{\"path\":\"src/main.c\",\"edits\":[{\"oldText\":\"old\","
				  "\"newText\":\"new\"}]}");
	add_tool_call(&message, "call5", "ls", "{\"path\":\"src\",\"limit\":10}");
	add_tool_call(&message, "call6", "find", "{\"pattern\":\"*.c\",\"path\":\"src\"}");
	add_tool_call(&message, "call7", "grep",
				  "{\"pattern\":\"main\",\"path\":\"src\",\"glob\":\"*.c\"}");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, NULL, &err), TAU_OK);
	tau_ai_message_free(&message);

	tau_ai_message_init(&result, TAU_AI_ROLE_TOOL_RESULT, 2);
	content = tau_ai_message_add(&result, TAU_AI_CONTENT_TOOL_RESULT, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_tool_result(content, "call1", "bash",
														"tool <failed>", 13, true, &err),
						 TAU_OK);
	}
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &result, NULL, &err), TAU_OK);
	tau_ai_message_free(&result);

	memset(&bash, 0, sizeof(bash));
	bash.command = "printf hi";
	bash.output = "hi\n";
	bash.exit_code = 0;
	bash.has_exit_code = true;
	bash.truncated = true;
	bash.full_output_path = "/tmp/full-output.log";
	bash.timestamp_ms = 1700000000000LL;
	bash.exclude_from_context = true;
	TAU_CHECK_INT_EQ(tau_session_append_bash_execution(session, &bash, NULL, &err), TAU_OK);

	TAU_CHECK_INT_EQ(tau_export_html(session, "tools.html", dir, &path, &err), TAU_OK);
	text = path != NULL ? read_text(path) : NULL;
	TAU_CHECK(text != NULL);
	if (text != NULL) {
		TAU_CHECK(strstr(text, "Tool: bash") != NULL);
		TAU_CHECK(strstr(text, "echo &lt;x&gt;") != NULL);
		TAU_CHECK(strstr(text, "Tool: read") != NULL);
		TAU_CHECK(strstr(text, "path: src/main.c") != NULL);
		TAU_CHECK(strstr(text, "offset: 2") != NULL);
		TAU_CHECK(strstr(text, "Tool: write") != NULL);
		TAU_CHECK(strstr(text, "written &lt;ok&gt;") != NULL);
		TAU_CHECK(strstr(text, "Tool: edit") != NULL);
		TAU_CHECK(strstr(text, "- old</div>") != NULL);
		TAU_CHECK(strstr(text, "+ new</div>") != NULL);
		TAU_CHECK(strstr(text, "Tool: ls") != NULL);
		TAU_CHECK(strstr(text, "Tool: find") != NULL);
		TAU_CHECK(strstr(text, "pattern: *.c") != NULL);
		TAU_CHECK(strstr(text, "Tool: grep") != NULL);
		TAU_CHECK(strstr(text, "glob: *.c") != NULL);
		TAU_CHECK(strstr(text, "tool-result error") != NULL);
		TAU_CHECK(strstr(text, "tool &lt;failed&gt;") != NULL);
		TAU_CHECK(strstr(text, "<article class=\"message bash-execution\">") != NULL);
		TAU_CHECK(strstr(text, "printf hi") != NULL);
		TAU_CHECK(strstr(text, "hi\n") != NULL);
		TAU_CHECK(strstr(text, "exit 0") != NULL);
		TAU_CHECK(strstr(text, "truncated") != NULL);
		TAU_CHECK(strstr(text, "full output: <code>/tmp/full-output.log</code>") != NULL);
		TAU_CHECK(strstr(text, "excluded from context") != NULL);
		TAU_CHECK(strstr(text, "<span>bash executions</span><strong>1</strong>") != NULL);
		free(text);
	}
	free(path);
	tau_session_free(session);
	tau_str_free(&session_path);
}

static void test_event_html(const char *dir) {
	tau_str session_path;
	tau_session *session = NULL;
	tau_err err;
	char *path = NULL;
	char *text;

	tau_str_init(&session_path);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_path_join(&session_path, dir, "events.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir, tau_str_cstr(&session_path), &session, &err), TAU_OK);
	append_text_message(session, TAU_AI_ROLE_USER, "before compaction");
	TAU_CHECK_INT_EQ(tau_session_append_model_change(session, "openai", "gpt-test", NULL, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_append_thinking_level_change(session, "high", NULL, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_append_compaction(session, "# Summary\n\nCompacted <body>",
												   "missing", 42, NULL, NULL, &err),
					 TAU_OK);

	TAU_CHECK_INT_EQ(tau_export_html(session, "events.html", dir, &path, &err), TAU_OK);
	text = path != NULL ? read_text(path) : NULL;
	TAU_CHECK(text != NULL);
	if (text != NULL) {
		TAU_CHECK(strstr(text, "<span class=\"event-kind\">Model</span>openai/gpt-test") != NULL);
		TAU_CHECK(strstr(text, "<span class=\"event-kind\">Thinking</span><code>high</code>") !=
				  NULL);
		TAU_CHECK(strstr(text, "<article class=\"message compaction\">") != NULL);
		TAU_CHECK(strstr(text, "<span class=\"role\">Compaction</span>") != NULL);
		TAU_CHECK(strstr(text, "<h1>Summary</h1>") != NULL);
		TAU_CHECK(strstr(text, "Compacted &lt;body&gt;") != NULL);
		TAU_CHECK(strstr(text, "<span>compactions</span><strong>1</strong>") != NULL);
		TAU_CHECK(strstr(text, "<span>entries</span><strong>4</strong>") != NULL);
		free(text);
	}
	free(path);
	tau_session_free(session);
	tau_str_free(&session_path);
}

static void test_custom_html(const char *dir) {
	tau_str session_path;
	tau_session *session = NULL;
	tau_err err;
	FILE *file;
	char *path = NULL;
	char *text;

	tau_str_init(&session_path);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_path_join(&session_path, dir, "custom-entries.jsonl", &err), TAU_OK);
	file = fopen(session_path.data, "wb");
	TAU_CHECK(file != NULL);
	if (file == NULL) {
		tau_str_free(&session_path);
		return;
	}
	fprintf(file,
			"{\"type\":\"session\",\"version\":3,\"id\":\"custom-html\","
			"\"timestamp\":\"2026-01-01T00:00:00.000Z\",\"cwd\":\"%s\"}\n",
			dir);
	fprintf(file,
			"{\"type\":\"message\",\"id\":\"m1\",\"parentId\":null,"
			"\"timestamp\":\"2026-01-01T00:00:01.000Z\",\"message\":{"
			"\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"hello\"}],"
			"\"timestamp\":1767225601000}}\n");
	fprintf(file,
			"{\"type\":\"custom_message\",\"id\":\"c1\",\"parentId\":\"m1\","
			"\"timestamp\":\"2026-01-01T00:00:02.000Z\",\"customType\":\"note\","
			"\"content\":[{\"type\":\"text\",\"text\":\"custom <note>\"},"
			"{\"type\":\"image\",\"data\":\"AAAA\",\"mimeType\":\"image/png\"}],"
			"\"display\":false}\n");
	fprintf(file,
			"{\"type\":\"branch_summary\",\"id\":\"b1\",\"parentId\":\"c1\","
			"\"timestamp\":\"2026-01-01T00:00:03.000Z\",\"summary\":\"# Branch\\n\\nsummary\","
			"\"fromId\":\"root\"}\n");
	TAU_CHECK_INT_EQ(fclose(file), 0);

	TAU_CHECK_INT_EQ(tau_session_open(session_path.data, &session, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_export_html(session, "custom-entries.html", dir, &path, &err), TAU_OK);
	text = path != NULL ? read_text(path) : NULL;
	TAU_CHECK(text != NULL);
	if (text != NULL) {
		TAU_CHECK(strstr(text, "<article class=\"message custom\">") != NULL);
		TAU_CHECK(strstr(text, "<span class=\"role\">Custom</span>") != NULL);
		TAU_CHECK(strstr(text, "<span class=\"badge\">note</span>") != NULL);
		TAU_CHECK(strstr(text, "<span class=\"badge excluded\">hidden</span>") != NULL);
		TAU_CHECK(strstr(text, "custom &lt;note&gt;") != NULL);
		TAU_CHECK(strstr(text, "<img alt=\"custom image\" src=\"data:image/png;base64,AAAA\">") !=
				  NULL);
		TAU_CHECK(strstr(text, "<article class=\"message branch-summary\">") != NULL);
		TAU_CHECK(strstr(text, "<h1>Branch</h1>") != NULL);
		TAU_CHECK(strstr(text, "<span>messages</span><strong>3</strong>") != NULL);
		TAU_CHECK(strstr(text, "<span>entries</span><strong>3</strong>") != NULL);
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
	test_event_html(dir.data);
	test_custom_html(dir.data);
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
		if (tau_path_join(&path, dir.data, "events.jsonl", &err) == TAU_OK) {
			(void)unlink(path.data);
		}
		tau_str_free(&path);
		tau_str_clear(&path);
		if (tau_path_join(&path, dir.data, "events.html", &err) == TAU_OK) {
			(void)unlink(path.data);
		}
		tau_str_free(&path);
		tau_str_clear(&path);
		if (tau_path_join(&path, dir.data, "custom-entries.jsonl", &err) == TAU_OK) {
			(void)unlink(path.data);
		}
		tau_str_free(&path);
		tau_str_clear(&path);
		if (tau_path_join(&path, dir.data, "custom-entries.html", &err) == TAU_OK) {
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
