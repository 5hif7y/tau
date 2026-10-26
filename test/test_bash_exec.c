#include "coding/bash_exec.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "test.h"

#include <string.h>
#include <unistd.h>

static void cleanup_result(tau_bash_result *result) {
	if (result->full_output_path != NULL) {
		tau_str dir;
		tau_err err;

		tau_str_init(&dir);
		tau_err_clear(&err);
		(void)tau_path_dirname(result->full_output_path, &dir, &err);
		(void)unlink(result->full_output_path);
		if (dir.len != 0) {
			(void)rmdir(dir.data);
		}
		tau_str_free(&dir);
	}
	tau_bash_result_free(result);
}

static void test_basic(const char *dir) {
	tau_bash_result result;
	tau_err err;

	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_bash_execute("printf hello", dir, &result, &err), TAU_OK);
	TAU_CHECK_STR_EQ(result.output, "hello");
	TAU_CHECK_INT_EQ(result.output_len, 5);
	TAU_CHECK(result.has_exit_code);
	TAU_CHECK_INT_EQ(result.exit_code, 0);
	TAU_CHECK(!result.cancelled);
	TAU_CHECK(!result.truncated);
	TAU_CHECK(result.full_output_path == NULL);
	tau_bash_result_free(&result);
}

static void test_exit_code(const char *dir) {
	tau_bash_result result;
	tau_err err;

	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_bash_execute("printf out; printf err >&2; exit 7", dir, &result,
									  &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.exit_code, 7);
	TAU_CHECK(strstr(result.output, "out") != NULL);
	TAU_CHECK(strstr(result.output, "err") != NULL);
	TAU_CHECK(!result.truncated);
	TAU_CHECK(result.full_output_path == NULL);
	tau_bash_result_free(&result);
}

static void test_sanitize(const char *dir) {
	tau_bash_result result;
	tau_err err;

	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_bash_execute("printf '\\033[31mred\\033[0m\\r\\n'", dir, &result,
									  &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.output, "red\n");
	TAU_CHECK_INT_EQ(result.output_len, 4);
	tau_bash_result_free(&result);

	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_bash_execute("printf '\\001a\\000b\\377c'", dir, &result, &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.output, "ab\xEF\xBF\xBD" "c");
	TAU_CHECK_INT_EQ(result.output_len, 6);
	tau_bash_result_free(&result);
}

static void test_line_truncation(const char *dir) {
	tau_bash_result result;
	tau_buf full;
	tau_err err;
	char *text;

	tau_buf_init(&full);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_bash_execute(
						 "i=0; while [ $i -lt 2101 ]; do echo line$i; i=$((i+1)); done", dir,
						 &result, &err),
					 TAU_OK);
	TAU_CHECK(result.truncated);
	TAU_CHECK(result.full_output_path != NULL);
	TAU_CHECK(strstr(result.output, "line101\n") != NULL);
	TAU_CHECK(strstr(result.output, "line2100\n") != NULL);
	TAU_CHECK(strstr(result.output, "line100\n") == NULL);
	if (result.full_output_path != NULL) {
		TAU_CHECK_INT_EQ(tau_fs_read_file(result.full_output_path, &full, &err), TAU_OK);
		text = (char *)malloc(full.len + 1);
		TAU_CHECK(text != NULL);
		if (text != NULL) {
			memcpy(text, full.data, full.len);
			text[full.len] = '\0';
			TAU_CHECK(strstr(text, "line0\n") != NULL);
			TAU_CHECK(strstr(text, "line2100\n") != NULL);
			free(text);
		}
	}
	tau_buf_free(&full);
	cleanup_result(&result);
}

static void test_byte_truncation(const char *dir) {
	tau_bash_result result;
	tau_buf full;
	tau_err err;

	tau_buf_init(&full);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_bash_execute(
						 "head -c 60000 /dev/zero | tr '\\0' x", dir, &result, &err),
					 TAU_OK);
	TAU_CHECK(result.truncated);
	TAU_CHECK_INT_EQ(result.output_len, 50 * 1024);
	TAU_CHECK(result.full_output_path != NULL);
	TAU_CHECK(strspn(result.output, "x") == result.output_len);
	if (result.full_output_path != NULL) {
		TAU_CHECK_INT_EQ(tau_fs_read_file(result.full_output_path, &full, &err), TAU_OK);
		TAU_CHECK_INT_EQ(full.len, 60000);
	}
	tau_buf_free(&full);
	cleanup_result(&result);
}

static void test_empty_command(const char *dir) {
	tau_bash_result result;
	tau_err err;

	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_bash_execute("", dir, &result, &err), TAU_OK);
	TAU_CHECK_STR_EQ(result.output, "");
	TAU_CHECK_INT_EQ(result.output_len, 0);
	TAU_CHECK_INT_EQ(result.exit_code, 0);
	TAU_CHECK(!result.truncated);
	tau_bash_result_free(&result);
}

static void test_invalid_cwd(const char *dir) {
	tau_bash_result result;
	tau_err err;

	(void)dir;
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_bash_execute("true", "/definitely/not/a/tau/directory", &result,
									  &err),
					 TAU_ERR_INVALID);
	TAU_CHECK(strstr(err.message, "working directory") != NULL);
}

int main(void) {
	tau_str dir;
	tau_err err;

	tau_str_init(&dir);
	tau_err_clear(&err);
	if (tau_fs_temp_dir(&dir, &err) != TAU_OK) {
		fprintf(stderr, "test_bash_exec: failed to create temp dir: %s\n", err.message);
		return 1;
	}
	test_basic(dir.data);
	test_exit_code(dir.data);
	test_sanitize(dir.data);
	test_line_truncation(dir.data);
	test_byte_truncation(dir.data);
	test_empty_command(dir.data);
	test_invalid_cwd(dir.data);
	(void)rmdir(dir.data);
	tau_str_free(&dir);
	TAU_TEST_REPORT("test_bash_exec");
}
