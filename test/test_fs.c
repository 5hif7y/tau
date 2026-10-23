#include "platform/fs.h"
#include "platform/path.h"
#include "test.h"

#include <string.h>
#include <unistd.h>

static void test_read_write(void) {
	tau_str dir;
	tau_str file;
	tau_buf buf;
	tau_err err;

	tau_str_init(&dir);
	tau_str_init(&file);
	tau_buf_init(&buf);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK(tau_fs_is_dir(dir.data));
	TAU_CHECK_INT_EQ(tau_path_join(&file, dir.data, "file.txt", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_write_file(file.data, "hello", 5, &err), TAU_OK);
	TAU_CHECK(tau_fs_exists(file.data));
	TAU_CHECK(!tau_fs_is_dir(file.data));
	TAU_CHECK_INT_EQ(tau_fs_read_file(file.data, &buf, &err), TAU_OK);
	TAU_CHECK_INT_EQ(buf.len, 5);
	TAU_CHECK_MEM_EQ(buf.data, "hello", 5);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(file.data, &err), TAU_OK);
	TAU_CHECK(!tau_fs_exists(file.data));
	TAU_CHECK_INT_EQ(tau_fs_remove_file(file.data, &err), TAU_ERR_IO);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_buf_free(&buf);
	tau_str_free(&file);
	tau_str_free(&dir);
}

static void test_mkdir_p(void) {
	tau_str dir;
	tau_str nested;
	tau_str file;
	tau_err err;

	tau_str_init(&dir);
	tau_str_init(&nested);
	tau_str_init(&file);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&nested, dir.data, "a/b", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(nested.data, &err), TAU_OK);
	TAU_CHECK(tau_fs_is_dir(nested.data));
	TAU_CHECK_INT_EQ(tau_path_join(&file, nested.data, "c.txt", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_write_file(file.data, "x", 1, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(file.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(nested.data), 0);
	TAU_CHECK_INT_EQ(tau_path_dirname(nested.data, &dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&file);
	tau_str_free(&nested);
	tau_str_free(&dir);
}

int main(void) {
	test_read_write();
	test_mkdir_p();
	TAU_TEST_REPORT("test_fs");
}
