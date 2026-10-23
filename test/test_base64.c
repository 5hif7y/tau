#include "core/base64.h"
#include "core/buf.h"
#include "core/str.h"
#include "test.h"

#include <string.h>

static void check_encode(const void *data, size_t len, const char *expected) {
	tau_str out;
	tau_err err;

	tau_str_init(&out);
	TAU_CHECK_INT_EQ(tau_base64_encode(data, len, &out, &err), TAU_OK);
	TAU_CHECK_STR_EQ(tau_str_cstr(&out), expected);
	tau_str_free(&out);
}

static void check_decode(const char *text, const char *expected, size_t expected_len) {
	tau_buf out;
	tau_err err;

	tau_buf_init(&out);
	TAU_CHECK_INT_EQ(tau_base64_decode(text, strlen(text), &out, &err), TAU_OK);
	TAU_CHECK_INT_EQ(out.len, expected_len);
	TAU_CHECK_MEM_EQ(out.data, expected, expected_len);
	tau_buf_free(&out);
}

static void test_known(void) {
	check_encode("", 0, "");
	check_encode("f", 1, "Zg==");
	check_encode("fo", 2, "Zm8=");
	check_encode("foo", 3, "Zm9v");
	check_encode("hello", 5, "aGVsbG8=");
	check_decode("aGVsbG8=", "hello", 5);
	check_decode("aGVsbG8", "hello", 5);
	check_decode("aGVs\nbG8=", "hello", 5);
	check_decode("", "", 0);
}

static void test_roundtrip(void) {
	unsigned char input[256];
	unsigned char *output;
	tau_str encoded;
	tau_buf decoded;
	tau_err err;
	size_t i;

	for (i = 0; i < sizeof(input); i++) {
		input[i] = (unsigned char)i;
	}
	tau_str_init(&encoded);
	tau_buf_init(&decoded);
	TAU_CHECK_INT_EQ(tau_base64_encode(input, sizeof(input), &encoded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_base64_decode(encoded.data, encoded.len, &decoded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(decoded.len, sizeof(input));
	TAU_CHECK_MEM_EQ(decoded.data, input, sizeof(input));
	output = decoded.data;
	TAU_CHECK(output != NULL);
	tau_buf_free(&decoded);
	tau_str_free(&encoded);
}

static void test_invalid(void) {
	tau_buf out;
	tau_str str;
	tau_err err;

	tau_buf_init(&out);
	TAU_CHECK_INT_EQ(tau_base64_decode("!", 1, &out, &err), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_base64_decode("A", 1, &out, &err), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_base64_decode("AA=A", 4, &out, &err), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_base64_decode("A===", 4, &out, &err), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_base64_decode("====", 4, &out, &err), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_base64_decode(NULL, 1, &out, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_base64_decode("AA", 2, NULL, &err), TAU_ERR_INVALID);
	tau_buf_free(&out);

	tau_str_init(&str);
	TAU_CHECK_INT_EQ(tau_base64_encode(NULL, 1, &str, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_base64_encode("x", 1, NULL, &err), TAU_ERR_INVALID);
	tau_str_free(&str);
}

int main(void) {
	test_known();
	test_roundtrip();
	test_invalid();
	TAU_TEST_REPORT("test_base64");
}
