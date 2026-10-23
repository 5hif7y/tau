#include "core/str.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static void test_append(void) {
	tau_str s;
	tau_err err;

	tau_str_init(&s);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_str_append_cstr(&s, "hello", &err), TAU_OK);
	TAU_CHECK_INT_EQ(s.len, 5);
	TAU_CHECK_STR_EQ(tau_str_cstr(&s), "hello");
	TAU_CHECK_INT_EQ(tau_str_append(&s, " world", 6, &err), TAU_OK);
	TAU_CHECK_STR_EQ(tau_str_cstr(&s), "hello world");
	TAU_CHECK_INT_EQ(tau_str_appendf(&s, &err, " %d", 42), TAU_OK);
	TAU_CHECK_STR_EQ(s.data, "hello world 42");
	tau_str_free(&s);
}

static void test_set_clear(void) {
	tau_str s;
	tau_err err;

	tau_str_init(&s);
	(void)tau_str_append_cstr(&s, "first", &err);
	TAU_CHECK_INT_EQ(tau_str_set(&s, "second", 6, &err), TAU_OK);
	TAU_CHECK_STR_EQ(s.data, "second");
	tau_str_clear(&s);
	TAU_CHECK_INT_EQ(s.len, 0);
	TAU_CHECK_STR_EQ(tau_str_cstr(&s), "");
	tau_str_free(&s);
}

static void test_growth(void) {
	tau_str s;
	tau_err err;
	char *chunk = (char *)malloc(5000);

	tau_str_init(&s);
	TAU_CHECK(chunk != NULL);
	if (chunk == NULL) {
		tau_str_free(&s);
		return;
	}
	memset(chunk, 'a', 5000);
	TAU_CHECK_INT_EQ(tau_str_reserve(&s, 100, &err), TAU_OK);
	TAU_CHECK(s.cap >= 100);
	TAU_CHECK_INT_EQ(tau_str_append(&s, chunk, 5000, &err), TAU_OK);
	TAU_CHECK_INT_EQ(s.len, 5000);
	TAU_CHECK_INT_EQ(s.data[4999], 'a');
	TAU_CHECK_INT_EQ(s.data[5000], '\0');
	free(chunk);
	tau_str_free(&s);
}

static void test_null_safe(void) {
	tau_str s;
	tau_err err;

	tau_str_init(&s);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_str_append_cstr(&s, NULL, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_str_append(&s, NULL, 0, &err), TAU_OK);
	tau_str_free(NULL);
	tau_str_clear(NULL);
	TAU_CHECK_STR_EQ(tau_str_cstr(NULL), "");
}

int main(void) {
	test_append();
	test_set_clear();
	test_growth();
	test_null_safe();
	TAU_TEST_REPORT("test_str");
}
