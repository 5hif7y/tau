#include "core/uuid.h"
#include "test.h"

#include <string.h>

static void test_v4(void) {
	tau_uuid first;
	tau_uuid second;
	tau_err err;

	TAU_CHECK_INT_EQ(tau_uuid_v4(&first, &err), TAU_OK);
	TAU_CHECK_INT_EQ((first.bytes[6] >> 4) & 0x0f, 4);
	TAU_CHECK_INT_EQ((first.bytes[8] >> 6) & 0x03, 2);
	TAU_CHECK_INT_EQ(tau_uuid_v4(&second, &err), TAU_OK);
	TAU_CHECK(memcmp(first.bytes, second.bytes, sizeof(first.bytes)) != 0);
	TAU_CHECK_INT_EQ(tau_uuid_v4(NULL, &err), TAU_ERR_INVALID);
}

static void test_format_parse(void) {
	tau_uuid uuid;
	tau_uuid parsed;
	char text[37];

	TAU_CHECK_INT_EQ(tau_uuid_v4(&uuid, NULL), TAU_OK);
	tau_uuid_format(&uuid, text);
	TAU_CHECK_INT_EQ(strlen(text), 36);
	TAU_CHECK_INT_EQ(text[8], '-');
	TAU_CHECK_INT_EQ(text[13], '-');
	TAU_CHECK_INT_EQ(text[18], '-');
	TAU_CHECK_INT_EQ(text[23], '-');
	TAU_CHECK_INT_EQ(tau_uuid_parse(text, &parsed), TAU_OK);
	TAU_CHECK_MEM_EQ(parsed.bytes, uuid.bytes, sizeof(uuid.bytes));
}

static void test_v4_string(void) {
	char text[37];
	tau_uuid parsed;
	tau_err err;

	TAU_CHECK_INT_EQ(tau_uuid_v4_string(text, &err), TAU_OK);
	TAU_CHECK_INT_EQ(strlen(text), 36);
	TAU_CHECK_INT_EQ(tau_uuid_parse(text, &parsed), TAU_OK);
	TAU_CHECK_INT_EQ((parsed.bytes[6] >> 4) & 0x0f, 4);
	TAU_CHECK_INT_EQ((parsed.bytes[8] >> 6) & 0x03, 2);
	TAU_CHECK_INT_EQ(tau_uuid_v4_string(NULL, &err), TAU_ERR_INVALID);
}

static void test_invalid(void) {
	tau_uuid uuid;

	TAU_CHECK_INT_EQ(tau_uuid_parse(NULL, &uuid), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_uuid_parse("", &uuid), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_uuid_parse("not-a-uuid", &uuid), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_uuid_parse("00000000-0000-4000-8000-00000000000", &uuid), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_uuid_parse("00000000-0000-4000-8000-0000000000000", &uuid), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_uuid_parse("g0000000-0000-4000-8000-000000000000", &uuid), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_uuid_parse("00000000000040008000000000000000", &uuid), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_uuid_parse("00000000-0000-4000-8000-000000000000", &uuid), TAU_OK);
}

int main(void) {
	test_v4();
	test_format_parse();
	test_v4_string();
	test_invalid();
	TAU_TEST_REPORT("test_uuid");
}
