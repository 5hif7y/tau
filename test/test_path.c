#include "platform/fs.h"
#include "platform/path.h"
#include "test.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static void check_normalize(const char *input, const char *expected) {
	tau_str out;
	tau_err err;

	tau_str_init(&out);
	TAU_CHECK_INT_EQ(tau_path_normalize(input, &out, &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, expected);
	tau_str_free(&out);
}

static void test_normalize(void) {
	check_normalize("a/b/../c", "a/c");
	check_normalize("/a//b/./c/../", "/a/b");
	check_normalize("../../a", "../../a");
	check_normalize("", ".");
	check_normalize(".", ".");
	check_normalize("/", "/");
	check_normalize("//a///b", "/a/b");
}

static void test_join(void) {
	tau_str out;
	tau_err err;

	tau_str_init(&out);
	TAU_CHECK_INT_EQ(tau_path_join(&out, "a", "b", &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, "a/b");
	TAU_CHECK_INT_EQ(tau_path_join(&out, "/a", "/b", &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, "/b");
	TAU_CHECK_INT_EQ(tau_path_join(&out, "", "b", &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, "b");
	TAU_CHECK_INT_EQ(tau_path_join(&out, "a", "b/../c", &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, "a/c");
	tau_str_free(&out);
}

static void test_parts(void) {
	tau_str out;
	tau_err err;

	tau_str_init(&out);
	TAU_CHECK_INT_EQ(tau_path_dirname("/a/b", &out, &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, "/a");
	TAU_CHECK_INT_EQ(tau_path_dirname("foo", &out, &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, ".");
	TAU_CHECK_INT_EQ(tau_path_dirname("/", &out, &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, "/");
	TAU_CHECK_INT_EQ(tau_path_basename("/a/b.txt", &out, &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, "b.txt");
	TAU_CHECK_INT_EQ(tau_path_basename("/", &out, &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, "/");
	TAU_CHECK_INT_EQ(tau_path_basename("foo/", &out, &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, "foo");
	TAU_CHECK(tau_path_is_absolute("/a"));
	TAU_CHECK(!tau_path_is_absolute("a"));
	tau_str_free(&out);
}

static void test_canonical(void) {
	tau_str base;
	tau_str sub;
	tau_str input;
	tau_str expected;
	tau_str actual;
	tau_err err;

	tau_str_init(&base);
	tau_str_init(&sub);
	tau_str_init(&input);
	tau_str_init(&expected);
	tau_str_init(&actual);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&sub, base.data, "sub", &err), TAU_OK);
	TAU_CHECK_INT_EQ(mkdir(sub.data, 0700), 0);
	TAU_CHECK_INT_EQ(tau_path_join(&input, sub.data, "..", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_canonical(base.data, &expected, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_canonical(input.data, &actual, &err), TAU_OK);
	TAU_CHECK_STR_EQ(actual.data, expected.data);
	TAU_CHECK_INT_EQ(rmdir(sub.data), 0);
	TAU_CHECK_INT_EQ(rmdir(base.data), 0);
	tau_str_free(&actual);
	tau_str_free(&expected);
	tau_str_free(&input);
	tau_str_free(&sub);
	tau_str_free(&base);
}

static void test_tilde(void) {
	tau_str out;
	tau_err err;

	tau_str_init(&out);
	TAU_CHECK_INT_EQ(setenv("HOME", "/home/tau", 1), 0);
	TAU_CHECK_INT_EQ(tau_path_expand_tilde("~/x", &out, &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, "/home/tau/x");
	TAU_CHECK_INT_EQ(tau_path_expand_tilde("~", &out, &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, "/home/tau");
	TAU_CHECK_INT_EQ(tau_path_expand_tilde("x/y", &out, &err), TAU_OK);
	TAU_CHECK_STR_EQ(out.data, "x/y");
	tau_str_free(&out);
}

int main(void) {
	test_normalize();
	test_join();
	test_parts();
	test_canonical();
	test_tilde();
	TAU_TEST_REPORT("test_path");
}
