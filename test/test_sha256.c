#include "core/sha256.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static void check_hex(const void *data, size_t len, const char *expected) {
	unsigned char digest[32];
	char hex[65];

	tau_sha256_sum(data, len, digest);
	tau_sha256_hex(digest, hex);
	TAU_CHECK_STR_EQ(hex, expected);
}

static void test_vectors(void) {
	check_hex("", 0,
			  "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	check_hex("abc", 3,
			  "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	check_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56,
			  "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

static void test_incremental(void) {
	tau_sha256 ctx;
	unsigned char digest[32];
	char hex[65];

	tau_sha256_init(&ctx);
	tau_sha256_update(&ctx, "a", 1);
	tau_sha256_update(&ctx, "b", 1);
	tau_sha256_update(&ctx, "c", 1);
	tau_sha256_final(&ctx, digest);
	tau_sha256_hex(digest, hex);
	TAU_CHECK_STR_EQ(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

static void test_million_a(void) {
	unsigned char *data = (unsigned char *)malloc(1000000);
	unsigned char digest[32];
	char hex[65];
	size_t i;

	TAU_CHECK(data != NULL);
	if (data == NULL) {
		return;
	}
	for (i = 0; i < 1000000; i++) {
		data[i] = 'a';
	}
	tau_sha256_sum(data, 1000000, digest);
	tau_sha256_hex(digest, hex);
	TAU_CHECK_STR_EQ(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
	free(data);
}

static void test_invalid(void) {
	tau_sha256 ctx;
	unsigned char digest[32];
	char hex[65];

	tau_sha256_init(&ctx);
	tau_sha256_update(&ctx, NULL, 0);
	tau_sha256_final(&ctx, digest);
	tau_sha256_hex(digest, hex);
	TAU_CHECK_STR_EQ(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	tau_sha256_update(NULL, "x", 1);
	tau_sha256_final(NULL, digest);
	tau_sha256_hex(NULL, hex);
	tau_sha256_sum(NULL, 0, NULL);
}

int main(void) {
	test_vectors();
	test_incremental();
	test_million_a();
	test_invalid();
	TAU_TEST_REPORT("test_sha256");
}
