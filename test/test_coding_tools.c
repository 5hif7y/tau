#include "agent/types.h"
#include "coding/tools.h"
#include "platform/fs.h"
#include "test.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void write_text(const char *path, const char *text) {
	tau_err err;

	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_fs_write_file(path, text, strlen(text), &err), TAU_OK);
}

static int run_tool(const tau_agent_tool *tool, const char *arguments_json,
					tau_agent_tool_result *result) {
	tau_agent_tool_call call;
	tau_err err;

	memset(&call, 0, sizeof(call));
	call.id = "call";
	call.name = tool->name;
	call.arguments_json = arguments_json;
	tau_agent_tool_result_init(result);
	tau_err_clear(&err);
	return tool->execute(NULL, &call, result, tool->userdata, &err);
}

static void test_read_basic(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[3];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 3, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(count, 3);
	(void)snprintf(path, sizeof(path), "%s/a.txt", dir);
	write_text(path, "alpha\nbeta\ngamma\n");
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[0], "{\"path\":\"a.txt\"}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "alpha\nbeta\ngamma");
	TAU_CHECK_INT_EQ(result.is_error, false);
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(remove(path), 0);
	tau_coding_tools_free(&tools);
}

static void test_read_offset_limit(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[3];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 3, &count, &err), TAU_OK);
	(void)snprintf(path, sizeof(path), "%s/lines.txt", dir);
	write_text(path, "alpha\nbeta\ngamma\n");
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[0],
							  "{\"path\":\"lines.txt\",\"offset\":2,\"limit\":1}", &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "beta\n\n[1 more lines in file. Use offset=3 to continue.]");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[0], "{\"path\":\"lines.txt\",\"offset\":2}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "beta\ngamma");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[0], "{\"path\":\"lines.txt\",\"offset\":4}",
							  &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "beyond end of file") != NULL);
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(remove(path), 0);
	tau_coding_tools_free(&tools);
}

static void test_read_truncation(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[3];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 3, &count, &err), TAU_OK);
	(void)snprintf(path, sizeof(path), "%s/truncate.txt", dir);
	write_text(path, "alpha\nbeta\ngamma\n");
	tau_coding_tools_set_read_limits(&tools, 2, TAU_CODING_DEFAULT_MAX_BYTES);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[0], "{\"path\":\"truncate.txt\"}", &result),
					 TAU_OK);
	TAU_CHECK(strstr(result.text, "alpha\nbeta") == result.text);
	TAU_CHECK(strstr(result.text, "[Showing lines 1-2 of 3.") != NULL);
	TAU_CHECK(strstr(result.text, "Use offset=3 to continue.") != NULL);
	tau_agent_tool_result_free(&result);
	tau_coding_tools_set_read_limits(&tools, TAU_CODING_DEFAULT_MAX_LINES, 6);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[0], "{\"path\":\"truncate.txt\"}", &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text,
					 "alpha\n\n[Showing lines 1-1 of 3 (byte limit). Use offset=2 to continue.]");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(remove(path), 0);
	tau_coding_tools_free(&tools);
}

static void test_write_creates_dirs(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[3];
	tau_agent_tool_result result;
	tau_err err;
	tau_buf content;
	char path[512];
	char subdir[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 3, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[1],
							  "{\"path\":\"sub/out.txt\",\"content\":\"hello\\n\"}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "Successfully wrote to sub/out.txt");
	tau_agent_tool_result_free(&result);
	(void)snprintf(path, sizeof(path), "%s/sub/out.txt", dir);
	(void)snprintf(subdir, sizeof(subdir), "%s/sub", dir);
	tau_buf_init(&content);
	TAU_CHECK_INT_EQ(tau_fs_read_file(path, &content, &err), TAU_OK);
	TAU_CHECK_MEM_EQ(content.data, "hello\n", 6);
	tau_buf_free(&content);
	TAU_CHECK_INT_EQ(remove(path), 0);
	TAU_CHECK_INT_EQ(rmdir(subdir), 0);
	tau_coding_tools_free(&tools);
}

static void check_file(const char *path, const void *expected, size_t len) {
	tau_buf content;
	tau_err err;

	tau_buf_init(&content);
	TAU_CHECK_INT_EQ(tau_fs_read_file(path, &content, &err), TAU_OK);
	TAU_CHECK_MEM_EQ(content.data, expected, len);
	tau_buf_free(&content);
}

static void test_edit_basic(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[3];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 3, &count, &err), TAU_OK);
	(void)snprintf(path, sizeof(path), "%s/edit.txt", dir);
	write_text(path, "hello world\n");
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[2],
							  "{\"path\":\"edit.txt\",\"edits\":[{\"oldText\":\"world\","
							  "\"newText\":\"there\"}]}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "Successfully replaced 1 block(s) in edit.txt.");
	TAU_CHECK_INT_EQ(result.is_error, false);
	tau_agent_tool_result_free(&result);
	check_file(path, "hello there\n", 12);
	TAU_CHECK_INT_EQ(remove(path), 0);
	tau_coding_tools_free(&tools);
}

static void test_edit_multiple_and_crlf(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[3];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 3, &count, &err), TAU_OK);
	(void)snprintf(path, sizeof(path), "%s/crlf.txt", dir);
	TAU_CHECK_INT_EQ(tau_fs_write_file(path, "a\r\nb\r\nc\r\n", 9, &err), TAU_OK);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[2],
							  "{\"path\":\"crlf.txt\",\"edits\":["
							  "{\"oldText\":\"a\",\"newText\":\"A\"},"
							  "{\"oldText\":\"c\",\"newText\":\"C\"}]}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "Successfully replaced 2 block(s) in crlf.txt.");
	tau_agent_tool_result_free(&result);
	check_file(path, "A\r\nb\r\nC\r\n", 9);
	TAU_CHECK_INT_EQ(remove(path), 0);
	tau_coding_tools_free(&tools);
}

static void test_edit_preserves_bom(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[3];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;
	static const unsigned char source[] = {0xEF, 0xBB, 0xBF, 'h', 'i', '\n'};
	static const unsigned char expected[] = {0xEF, 0xBB, 0xBF, 'b', 'y', 'e', '\n'};

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 3, &count, &err), TAU_OK);
	(void)snprintf(path, sizeof(path), "%s/bom.txt", dir);
	TAU_CHECK_INT_EQ(tau_fs_write_file(path, source, sizeof(source), &err), TAU_OK);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[2],
							  "{\"path\":\"bom.txt\",\"edits\":[{\"oldText\":\"hi\","
							  "\"newText\":\"bye\"}]}",
							  &result),
					 TAU_OK);
	tau_agent_tool_result_free(&result);
	check_file(path, expected, sizeof(expected));
	TAU_CHECK_INT_EQ(remove(path), 0);
	tau_coding_tools_free(&tools);
}

static void test_edit_errors(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[3];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 3, &count, &err), TAU_OK);
	(void)snprintf(path, sizeof(path), "%s/errors.txt", dir);
	write_text(path, "foo foo\nabcdef\n");

	TAU_CHECK_INT_EQ(run_tool(&agent_tools[2],
							  "{\"path\":\"errors.txt\",\"edits\":[{\"oldText\":\"foo\","
							  "\"newText\":\"bar\"}]}",
							  &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "Found 2 occurrences") != NULL);
	tau_agent_tool_result_free(&result);

	TAU_CHECK_INT_EQ(run_tool(&agent_tools[2],
							  "{\"path\":\"errors.txt\",\"edits\":[{\"oldText\":\"zzz\","
							  "\"newText\":\"bar\"}]}",
							  &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "Could not find") != NULL);
	tau_agent_tool_result_free(&result);

	TAU_CHECK_INT_EQ(run_tool(&agent_tools[2],
							  "{\"path\":\"errors.txt\",\"edits\":["
							  "{\"oldText\":\"abc\",\"newText\":\"x\"},"
							  "{\"oldText\":\"cde\",\"newText\":\"y\"}]}",
							  &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "overlap") != NULL);
	tau_agent_tool_result_free(&result);

	TAU_CHECK_INT_EQ(run_tool(&agent_tools[2],
							  "{\"path\":\"errors.txt\",\"edits\":[{\"oldText\":\"\","
							  "\"newText\":\"x\"}]}",
							  &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "must not be empty") != NULL);
	tau_agent_tool_result_free(&result);

	TAU_CHECK_INT_EQ(run_tool(&agent_tools[2],
							  "{\"path\":\"errors.txt\",\"edits\":[{\"oldText\":\"abcdef\","
							  "\"newText\":\"abcdef\"}]}",
							  &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "No changes made") != NULL);
	tau_agent_tool_result_free(&result);

	TAU_CHECK_INT_EQ(run_tool(&agent_tools[2],
							  "{\"path\":\"missing.txt\",\"edits\":[{\"oldText\":\"a\","
							  "\"newText\":\"b\"}]}",
							  &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "Could not edit file") != NULL);
	tau_agent_tool_result_free(&result);

	TAU_CHECK_INT_EQ(remove(path), 0);
	tau_coding_tools_free(&tools);
}

static void test_read_rejects_binary(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[3];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;
	static const unsigned char binary[] = {0x01, 0x00, 0x02};

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 3, &count, &err), TAU_OK);
	(void)snprintf(path, sizeof(path), "%s/binary.bin", dir);
	TAU_CHECK_INT_EQ(tau_fs_write_file(path, binary, sizeof(binary), &err), TAU_OK);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[0], "{\"path\":\"binary.bin\"}", &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "binary") != NULL);
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(remove(path), 0);
	tau_coding_tools_free(&tools);
}

static void test_read_empty_file(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[3];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 3, &count, &err), TAU_OK);
	(void)snprintf(path, sizeof(path), "%s/empty.txt", dir);
	write_text(path, "");
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[0], "{\"path\":\"empty.txt\"}", &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.text_len, 0);
	TAU_CHECK_INT_EQ(result.is_error, false);
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(remove(path), 0);
	tau_coding_tools_free(&tools);
}

int main(void) {
	tau_str dir;
	tau_err err;

	tau_str_init(&dir);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	if (dir.data == NULL) {
		TAU_TEST_REPORT("test_coding_tools");
	}
	test_read_basic(dir.data);
	test_read_offset_limit(dir.data);
	test_read_truncation(dir.data);
	test_write_creates_dirs(dir.data);
	test_edit_basic(dir.data);
	test_edit_multiple_and_crlf(dir.data);
	test_edit_preserves_bom(dir.data);
	test_edit_errors(dir.data);
	test_read_rejects_binary(dir.data);
	test_read_empty_file(dir.data);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&dir);
	TAU_TEST_REPORT("test_coding_tools");
}
