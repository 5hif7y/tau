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
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(count, 7);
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
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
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
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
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
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	tau_buf content;
	char path[512];
	char subdir[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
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
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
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
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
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
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;
	static const unsigned char source[] = {0xEF, 0xBB, 0xBF, 'h', 'i', '\n'};
	static const unsigned char expected[] = {0xEF, 0xBB, 0xBF, 'b', 'y', 'e', '\n'};

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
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
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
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

static void test_ls_basic(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	char sub[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	(void)snprintf(path, sizeof(path), "%s/b.txt", dir);
	write_text(path, "b");
	(void)snprintf(path, sizeof(path), "%s/A.txt", dir);
	write_text(path, "a");
	(void)snprintf(sub, sizeof(sub), "%s/sub", dir);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(sub, &err), TAU_OK);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[3], "{}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "A.txt\nb.txt\nsub/");
	TAU_CHECK_INT_EQ(result.is_error, false);
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[3], "{\"limit\":1}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "A.txt\n\n[1 entries limit reached. Use limit=2 for more]");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[3], "{\"path\":\"sub\"}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "(empty directory)");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[3], "{\"path\":\"missing\"}", &result), TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "Path not found") != NULL);
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(rmdir(sub), 0);
	(void)snprintf(path, sizeof(path), "%s/b.txt", dir);
	TAU_CHECK_INT_EQ(remove(path), 0);
	(void)snprintf(path, sizeof(path), "%s/A.txt", dir);
	TAU_CHECK_INT_EQ(remove(path), 0);
	tau_coding_tools_free(&tools);
}

static void test_find_glob_and_skip(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char src[512];
	char nested[512];
	char git[512];
	char modules[512];
	char pkg[512];
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	(void)snprintf(src, sizeof(src), "%s/src", dir);
	(void)snprintf(nested, sizeof(nested), "%s/src/nested", dir);
	(void)snprintf(git, sizeof(git), "%s/.git", dir);
	(void)snprintf(modules, sizeof(modules), "%s/node_modules", dir);
	(void)snprintf(pkg, sizeof(pkg), "%s/node_modules/pkg", dir);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(src, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(nested, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(git, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(pkg, &err), TAU_OK);
	(void)snprintf(path, sizeof(path), "%s/src/a.ts", dir);
	write_text(path, "a");
	(void)snprintf(path, sizeof(path), "%s/src/b.json", dir);
	write_text(path, "b");
	(void)snprintf(path, sizeof(path), "%s/src/nested/c.ts", dir);
	write_text(path, "c");
	(void)snprintf(path, sizeof(path), "%s/.git/ignored.ts", dir);
	write_text(path, "ignored");
	(void)snprintf(path, sizeof(path), "%s/node_modules/pkg/d.ts", dir);
	write_text(path, "ignored");

	TAU_CHECK_INT_EQ(run_tool(&agent_tools[4], "{\"pattern\":\"*.ts\"}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "src/a.ts\nsrc/nested/c.ts");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[4], "{\"pattern\":\"**/*.json\",\"path\":\"src\"}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "b.json");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[4], "{\"pattern\":\"**/*.ts\",\"path\":\"src\"}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "a.ts\nnested/c.ts");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[4], "{\"pattern\":\"*.ts\",\"path\":\"src\",\"limit\":1}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "a.ts\n\n[1 results limit reached]");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[4], "{\"pattern\":\"*.zzz\"}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "No files found matching pattern");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[4], "{\"pattern\":\"*.ts\",\"path\":\"missing\"}",
							  &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "Path not found") != NULL);
	tau_agent_tool_result_free(&result);

	(void)snprintf(path, sizeof(path), "%s/src/nested/c.ts", dir);
	TAU_CHECK_INT_EQ(remove(path), 0);
	(void)snprintf(path, sizeof(path), "%s/src/b.json", dir);
	TAU_CHECK_INT_EQ(remove(path), 0);
	(void)snprintf(path, sizeof(path), "%s/src/a.ts", dir);
	TAU_CHECK_INT_EQ(remove(path), 0);
	(void)snprintf(path, sizeof(path), "%s/.git/ignored.ts", dir);
	TAU_CHECK_INT_EQ(remove(path), 0);
	(void)snprintf(path, sizeof(path), "%s/node_modules/pkg/d.ts", dir);
	TAU_CHECK_INT_EQ(remove(path), 0);
	TAU_CHECK_INT_EQ(rmdir(nested), 0);
	TAU_CHECK_INT_EQ(rmdir(src), 0);
	TAU_CHECK_INT_EQ(rmdir(git), 0);
	TAU_CHECK_INT_EQ(rmdir(pkg), 0);
	TAU_CHECK_INT_EQ(rmdir(modules), 0);
	tau_coding_tools_free(&tools);
}

static void test_grep_search(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char root[512];
	char sub[512];
	char git[512];
	char modules[512];
	char pkg[512];
	char path[1024];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	(void)snprintf(root, sizeof(root), "%s/grepdir", dir);
	(void)snprintf(sub, sizeof(sub), "%s/grepdir/sub", dir);
	(void)snprintf(git, sizeof(git), "%s/grepdir/.git", dir);
	(void)snprintf(modules, sizeof(modules), "%s/grepdir/node_modules", dir);
	(void)snprintf(pkg, sizeof(pkg), "%s/grepdir/node_modules/pkg", dir);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(root, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(sub, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(git, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(pkg, &err), TAU_OK);
	(void)snprintf(path, sizeof(path), "%s/a.txt", root);
	write_text(path, "alpha\nbeta\ngamma\n");
	(void)snprintf(path, sizeof(path), "%s/b.txt", root);
	write_text(path, "Alpha\nBETA\ndelta\n");
	(void)snprintf(path, sizeof(path), "%s/c.md", root);
	write_text(path, "alpha in markdown\n");
	(void)snprintf(path, sizeof(path), "%s/ctx.txt", root);
	write_text(path, "one\ntwo\nthree\nfour\n");
	(void)snprintf(path, sizeof(path), "%s/literal.txt", root);
	write_text(path, "a.b\naxb\n");
	(void)snprintf(path, sizeof(path), "%s/sub/d.txt", root);
	write_text(path, "alpha\n");
	(void)snprintf(path, sizeof(path), "%s/.git/ignored.txt", root);
	write_text(path, "needle\n");
	(void)snprintf(path, sizeof(path), "%s/node_modules/pkg/ignored.txt", root);
	write_text(path, "needle\n");

	TAU_CHECK_INT_EQ(run_tool(&agent_tools[5],
							  "{\"pattern\":\"alpha\",\"path\":\"grepdir\",\"glob\":\"*.txt\"}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "a.txt:1: alpha\nsub/d.txt:1: alpha");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[5],
							  "{\"pattern\":\"alpha\",\"path\":\"grepdir\",\"glob\":\"*.txt\","
							  "\"ignoreCase\":true}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "a.txt:1: alpha\nb.txt:1: Alpha\nsub/d.txt:1: alpha");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[5],
							  "{\"pattern\":\"alpha\",\"path\":\"grepdir\",\"glob\":\"*.md\"}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "c.md:1: alpha in markdown");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[5],
							  "{\"pattern\":\"three\",\"path\":\"grepdir\","
							  "\"glob\":\"ctx.txt\",\"context\":1}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "ctx.txt-2- two\nctx.txt:3: three\nctx.txt-4- four");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[5],
							  "{\"pattern\":\".\",\"path\":\"grepdir\","
							  "\"glob\":\"literal.txt\",\"literal\":true}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "literal.txt:1: a.b");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[5],
							  "{\"pattern\":\"alpha\",\"path\":\"grepdir\","
							  "\"glob\":\"*.txt\",\"limit\":1}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text,
					 "a.txt:1: alpha\n\n[1 matches limit reached. Use limit=2 for more, or refine pattern]");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[5],
							  "{\"pattern\":\"needle\",\"path\":\"grepdir\",\"glob\":\"*.txt\"}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "No matches found");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[5],
							  "{\"pattern\":\"[\",\"path\":\"grepdir\"}", &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "Invalid pattern") != NULL);
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[5],
							  "{\"pattern\":\"alpha\",\"path\":\"missing\"}", &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "Path not found") != NULL);
	tau_agent_tool_result_free(&result);

	(void)snprintf(path, sizeof(path), "%s/sub/d.txt", root);
	TAU_CHECK_INT_EQ(remove(path), 0);
	(void)snprintf(path, sizeof(path), "%s/literal.txt", root);
	TAU_CHECK_INT_EQ(remove(path), 0);
	(void)snprintf(path, sizeof(path), "%s/ctx.txt", root);
	TAU_CHECK_INT_EQ(remove(path), 0);
	(void)snprintf(path, sizeof(path), "%s/c.md", root);
	TAU_CHECK_INT_EQ(remove(path), 0);
	(void)snprintf(path, sizeof(path), "%s/b.txt", root);
	TAU_CHECK_INT_EQ(remove(path), 0);
	(void)snprintf(path, sizeof(path), "%s/a.txt", root);
	TAU_CHECK_INT_EQ(remove(path), 0);
	(void)snprintf(path, sizeof(path), "%s/.git/ignored.txt", root);
	TAU_CHECK_INT_EQ(remove(path), 0);
	(void)snprintf(path, sizeof(path), "%s/node_modules/pkg/ignored.txt", root);
	TAU_CHECK_INT_EQ(remove(path), 0);
	TAU_CHECK_INT_EQ(rmdir(sub), 0);
	TAU_CHECK_INT_EQ(rmdir(git), 0);
	TAU_CHECK_INT_EQ(rmdir(pkg), 0);
	TAU_CHECK_INT_EQ(rmdir(modules), 0);
	TAU_CHECK_INT_EQ(rmdir(root), 0);
	tau_coding_tools_free(&tools);
}

static void test_bash_basic(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[6],
							  "{\"command\":\"printf 'hello\\\\n'; printf 'oops' >&2\"}",
							  &result),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "hello\noops");
	TAU_CHECK_INT_EQ(result.is_error, false);
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[6], "{\"command\":\"printf hi > bash-out.txt\"}",
							  &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, false);
	tau_agent_tool_result_free(&result);
	(void)snprintf(path, sizeof(path), "%s/bash-out.txt", dir);
	check_file(path, "hi", 2);
	TAU_CHECK_INT_EQ(remove(path), 0);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[6], "{\"command\":\"exit 7\"}", &result), TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK_STR_EQ(result.text, "(no output)\n\nCommand exited with code 7");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[6], "{\"command\":\"sleep 5\",\"timeout\":1}",
							  &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "Command timed out after 1 seconds") != NULL);
	tau_agent_tool_result_free(&result);
	TAU_CHECK_INT_EQ(run_tool(&agent_tools[6], "{\"command\":\"true\",\"timeout\":0}",
							  &result),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK(strstr(result.text, "Invalid timeout") != NULL);
	tau_agent_tool_result_free(&result);
	tau_coding_tools_free(&tools);
}

static void test_read_rejects_binary(const char *dir) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;
	static const unsigned char binary[] = {0x01, 0x00, 0x02};

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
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
	tau_agent_tool agent_tools[7];
	tau_agent_tool_result result;
	tau_err err;
	char path[512];
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_set_cwd(&tools, dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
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

static void test_tool_selection(void) {
	tau_coding_tools tools;
	tau_agent_tool agent_tools[7];
	tau_err err;
	size_t count;

	tau_coding_tools_init(&tools);
	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_select(agent_tools, &count, "read,write", NULL, false,
											 &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(count, 2);
	TAU_CHECK_STR_EQ(agent_tools[0].name, "read");
	TAU_CHECK_STR_EQ(agent_tools[1].name, "write");

	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_select(agent_tools, &count, "*", NULL, false, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(count, 7);

	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_select(agent_tools, &count, "re*", NULL, false, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(count, 1);
	TAU_CHECK_STR_EQ(agent_tools[0].name, "read");

	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_select(agent_tools, &count, NULL, "bash,write", false,
											 &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(count, 5);
	TAU_CHECK_STR_EQ(agent_tools[0].name, "read");
	TAU_CHECK_STR_EQ(agent_tools[4].name, "grep");

	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_select(agent_tools, &count, "-bash,-write", NULL, false,
											 &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(count, 5);

	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_select(agent_tools, &count, "+read,-read,-bash", NULL,
											 false, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(count, 5);

	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_select(agent_tools, &count, "read", NULL, true, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(count, 0);

	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_select(agent_tools, &count, "read,-write", NULL, false,
											 &err),
					 TAU_ERR_INVALID);

	TAU_CHECK_INT_EQ(tau_coding_tools_make(&tools, agent_tools, 7, &count, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_coding_tools_select(agent_tools, &count, "", NULL, false, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(count, 7);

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
	test_ls_basic(dir.data);
	test_find_glob_and_skip(dir.data);
	test_grep_search(dir.data);
	test_bash_basic(dir.data);
	test_read_rejects_binary(dir.data);
	test_read_empty_file(dir.data);
	test_tool_selection();
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&dir);
	TAU_TEST_REPORT("test_coding_tools");
}
