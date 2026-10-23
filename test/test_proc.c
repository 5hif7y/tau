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

int main(void) {
	test_pid();
	test_cwd();
	test_exe();
	TAU_TEST_REPORT("test_proc");
}
