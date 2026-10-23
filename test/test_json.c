#include "core/json.h"
#include "test.h"

#include <string.h>

static void test_parse(void) {
	tau_json json;
	tau_err err;
	const char *text = "{\"name\":\"tau\",\"n\":42,\"ok\":true,\"arr\":[1,2,3]}";
	bool flag = false;
	int64_t number = 0;

	tau_json_init(&json);
	TAU_CHECK_INT_EQ(tau_json_parse(&json, text, strlen(text), &err), TAU_OK);
	TAU_CHECK(tau_json_is_object(&json));
	TAU_CHECK(!tau_json_is_array(&json));
	TAU_CHECK_STR_EQ(tau_json_get_str(&json, "name"), "tau");
	TAU_CHECK(tau_json_get_int(&json, "n", &number));
	TAU_CHECK_INT_EQ(number, 42);
	TAU_CHECK(tau_json_get_bool(&json, "ok", &flag));
	TAU_CHECK(flag);
	TAU_CHECK_INT_EQ(tau_json_get_array_len(&json, "arr"), 3);
	TAU_CHECK(tau_json_get_str(&json, "missing") == NULL);
	TAU_CHECK(!tau_json_get_int(&json, "name", &number));
	tau_json_free(&json);
}

static void test_write_roundtrip(void) {
	tau_json json;
	tau_json copy;
	tau_err err;
	tau_str out;
	const char *text = "{\"name\":\"tau\",\"n\":42}";

	tau_str_init(&out);
	tau_json_init(&json);
	tau_json_init(&copy);
	TAU_CHECK_INT_EQ(tau_json_parse(&json, text, strlen(text), &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_json_write(&json, &out, &err), TAU_OK);
	TAU_CHECK(strstr(out.data, "\"name\":\"tau\"") != NULL);
	TAU_CHECK(strstr(out.data, "\"n\":42") != NULL);
	TAU_CHECK_INT_EQ(tau_json_parse(&copy, out.data, out.len, &err), TAU_OK);
	TAU_CHECK_STR_EQ(tau_json_get_str(&copy, "name"), "tau");
	tau_json_free(&copy);
	tau_json_free(&json);
	tau_str_free(&out);
}

static void test_invalid(void) {
	tau_json json;
	tau_err err;

	tau_json_init(&json);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_json_parse(&json, "{", 1, &err), TAU_ERR_JSON);
	TAU_CHECK_INT_EQ(err.code, TAU_ERR_JSON);
	TAU_CHECK(strstr(err.message, "parse error") != NULL);
	TAU_CHECK_INT_EQ(tau_json_parse(NULL, "{}", 2, &err), TAU_ERR_INVALID);
	tau_json_free(NULL);
	tau_json_free(&json);
}

int main(void) {
	test_parse();
	test_write_roundtrip();
	test_invalid();
	TAU_TEST_REPORT("test_json");
}
