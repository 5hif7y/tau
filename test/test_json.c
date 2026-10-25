#include "core/json.h"
#include "test.h"

#include <string.h>

static void test_parse(void) {
	tau_json json;
	tau_err err;
	const char *text =
		"{\"name\":\"tau\",\"n\":42,\"ok\":true,\"arr\":[1,\"x\",3],"
		"\"obj\":{\"s\":\"v\",\"b\":false,\"i\":7}}";
	const char *nested_str = NULL;
	bool flag = false;
	bool nested_bool = true;
	int64_t number = 0;
	int64_t nested_int = 0;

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
	TAU_CHECK(tau_json_has_key(&json, "name"));
	TAU_CHECK(!tau_json_has_key(&json, "missing"));
	TAU_CHECK_STR_EQ(tau_json_get_array_str(&json, "arr", 1), "x");
	TAU_CHECK(tau_json_get_array_str(&json, "arr", 0) == NULL);
	TAU_CHECK(tau_json_get_array_str(&json, "arr", 3) == NULL);
	TAU_CHECK(tau_json_get_nested_str(&json, "obj", "s", &nested_str));
	TAU_CHECK_STR_EQ(nested_str, "v");
	TAU_CHECK(tau_json_get_nested_bool(&json, "obj", "b", &nested_bool));
	TAU_CHECK(!nested_bool);
	TAU_CHECK(tau_json_get_nested_int(&json, "obj", "i", &nested_int));
	TAU_CHECK_INT_EQ(nested_int, 7);
	TAU_CHECK(!tau_json_get_nested_str(&json, "name", "s", &nested_str));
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
