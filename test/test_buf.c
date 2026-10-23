#include "core/buf.h"
#include "test.h"

#include <string.h>

static void test_append_consume(void) {
	tau_buf b;
	tau_err err;

	tau_buf_init(&b);
	TAU_CHECK_INT_EQ(tau_buf_append(&b, "abcdef", 6, &err), TAU_OK);
	TAU_CHECK_INT_EQ(b.len, 6);
	tau_buf_consume(&b, 2);
	TAU_CHECK_INT_EQ(b.len, 4);
	TAU_CHECK_MEM_EQ(b.data, "cdef", 4);
	tau_buf_consume(&b, 100);
	TAU_CHECK_INT_EQ(b.len, 0);
	TAU_CHECK_INT_EQ(tau_buf_append(&b, "xyz", 3, &err), TAU_OK);
	TAU_CHECK_MEM_EQ(b.data, "xyz", 3);
	tau_buf_free(&b);
}

static void test_reserve(void) {
	tau_buf b;
	tau_err err;
	unsigned char data[1000];

	tau_buf_init(&b);
	memset(data, 0xab, sizeof(data));
	TAU_CHECK_INT_EQ(tau_buf_reserve(&b, 1000, &err), TAU_OK);
	TAU_CHECK(b.cap >= 1000);
	TAU_CHECK_INT_EQ(tau_buf_append(&b, data, sizeof(data), &err), TAU_OK);
	TAU_CHECK_INT_EQ(b.len, sizeof(data));
	TAU_CHECK_INT_EQ(b.data[999], 0xab);
	tau_buf_free(&b);
}

static void test_null_safe(void) {
	tau_buf b;

	tau_buf_init(&b);
	tau_buf_consume(NULL, 0);
	tau_buf_clear(NULL);
	tau_buf_free(NULL);
	TAU_CHECK_INT_EQ(tau_buf_append(&b, NULL, 0, NULL), TAU_OK);
	tau_buf_free(&b);
}

int main(void) {
	test_append_consume();
	test_reserve();
	test_null_safe();
	TAU_TEST_REPORT("test_buf");
}
