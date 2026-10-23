#include "core/err.h"
#include "test.h"

#include <errno.h>
#include <string.h>

static void test_clear(void) {
	tau_err err;

	err.code = TAU_ERR_IO;
	err.domain = "test";
	(void)strcpy(err.message, "boom");
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(err.code, TAU_OK);
	TAU_CHECK(err.domain == NULL);
	TAU_CHECK_STR_EQ(err.message, "");
}

static void test_set(void) {
	tau_err err;

	tau_err_set(&err, TAU_ERR_JSON, "json", "bad value %d", 7);
	TAU_CHECK_INT_EQ(err.code, TAU_ERR_JSON);
	TAU_CHECK_STR_EQ(err.domain, "json");
	TAU_CHECK_STR_EQ(err.message, "bad value 7");
}

static void test_set_errno(void) {
	tau_err err;

	errno = ENOENT;
	tau_err_set_errno(&err, "fs", "open");
	TAU_CHECK_INT_EQ(err.code, TAU_ERR_IO);
	TAU_CHECK(strstr(err.message, "open") != NULL);
	TAU_CHECK(strstr(err.message, strerror(ENOENT)) != NULL);
}

static void test_names(void) {
	TAU_CHECK_STR_EQ(tau_err_code_name(TAU_OK), "ok");
	TAU_CHECK_STR_EQ(tau_err_code_name(TAU_ERR_UTF8), "utf8");
	TAU_CHECK_STR_EQ(tau_err_code_name(TAU_ERR_PROVIDER), "provider");
	TAU_CHECK_STR_EQ(tau_err_code_name((tau_err_code)999), "unknown");
}

int main(void) {
	test_clear();
	test_set();
	test_set_errno();
	test_names();
	TAU_TEST_REPORT("test_err");
}
