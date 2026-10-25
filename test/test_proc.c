#include "platform/fs.h"
#include "platform/path.h"
#include "platform/proc.h"
#include "test.h"

static void test_pid(void) {
	TAU_CHECK(tau_proc_pid() > 0);
}

static void test_cwd(void) {
	tau_str cwd;
	tau_err err;

	tau_str_init(&cwd);
	TAU_CHECK_INT_EQ(tau_proc_cwd(&cwd, &err), TAU_OK);
	TAU_CHECK(tau_path_is_absolute(cwd.data));
	TAU_CHECK(tau_fs_is_dir(cwd.data));
	tau_str_free(&cwd);
}

static void test_exe(void) {
	tau_str exe;
	tau_err err;

	tau_str_init(&exe);
	TAU_CHECK_INT_EQ(tau_proc_exe(&exe, &err), TAU_OK);
	TAU_CHECK(exe.len > 0);
	TAU_CHECK(tau_path_is_absolute(exe.data));
	TAU_CHECK(tau_fs_exists(exe.data));
	tau_str_free(&exe);
}

static void test_run(void) {
	tau_buf output;
	tau_err err;
	int exit_code = -1;

	tau_buf_init(&output);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_proc_run("printf 'hello\\n'; printf 'oops' >&2", ".", 0, &output,
								  &exit_code, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(exit_code, 0);
	TAU_CHECK_MEM_EQ(output.data, "hello\noops", 10);
	TAU_CHECK_INT_EQ(tau_proc_run("exit 3", ".", 0, &output, &exit_code, &err), TAU_OK);
	TAU_CHECK_INT_EQ(exit_code, 3);
	TAU_CHECK_INT_EQ(tau_proc_run("sleep 5", ".", 50, &output, &exit_code, &err),
					 TAU_ERR_TIMEOUT);
	TAU_CHECK_INT_EQ(exit_code, 137);
	tau_buf_free(&output);
}

int main(void) {
	test_pid();
	test_cwd();
	test_exe();
	test_run();
	TAU_TEST_REPORT("test_proc");
}
