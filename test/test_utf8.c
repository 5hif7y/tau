#include "core/utf8.h"
#include "test.h"

#include <stdint.h>
#include <string.h>

static void test_valid(void) {
	size_t count = 0;
	uint32_t codepoint = 0;
	size_t consumed = 0;
	const char *emoji = "\xf0\x9f\x98\x80";

	TAU_CHECK(tau_utf8_valid("hello", 5));
	TAU_CHECK(tau_utf8_valid("caf\xc3\xa9", 5));
	TAU_CHECK(tau_utf8_valid("", 0));
	TAU_CHECK_INT_EQ(tau_utf8_count("hello", 5, &count, NULL), TAU_OK);
	TAU_CHECK_INT_EQ(count, 5);
	TAU_CHECK_INT_EQ(tau_utf8_count("caf\xc3\xa9", 5, &count, NULL), TAU_OK);
	TAU_CHECK_INT_EQ(count, 4);
	TAU_CHECK_INT_EQ(tau_utf8_decode(emoji, strlen(emoji), &codepoint, &consumed), TAU_OK);
	TAU_CHECK_INT_EQ(codepoint, 0x1f600);
	TAU_CHECK_INT_EQ(consumed, 4);
}

static void test_invalid(void) {
	size_t count = 0;
	uint32_t codepoint = 0;
	size_t consumed = 0;
	tau_err err;

	TAU_CHECK(!tau_utf8_valid("\xc3", 1));
	TAU_CHECK(!tau_utf8_valid("\xff", 1));
	TAU_CHECK_INT_EQ(tau_utf8_decode("\xc3", 1, &codepoint, &consumed), TAU_ERR_UTF8);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_utf8_count("\xc3", 1, &count, &err), TAU_ERR_UTF8);
	TAU_CHECK_INT_EQ(err.code, TAU_ERR_UTF8);
}

int main(void) {
	test_valid();
	test_invalid();
	TAU_TEST_REPORT("test_utf8");
}
