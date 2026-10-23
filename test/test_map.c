#include "core/map.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

static void test_put_get(void) {
	tau_map m;
	tau_err err;
	int a = 1;
	int b = 2;

	tau_map_init(&m);
	TAU_CHECK_INT_EQ(tau_map_put(&m, "a", &a, &err), TAU_OK);
	TAU_CHECK(tau_map_get(&m, "a") == &a);
	TAU_CHECK_INT_EQ(tau_map_len(&m), 1);
	TAU_CHECK_INT_EQ(tau_map_put(&m, "a", &b, &err), TAU_OK);
	TAU_CHECK(tau_map_get(&m, "a") == &b);
	TAU_CHECK_INT_EQ(tau_map_len(&m), 1);
	TAU_CHECK(tau_map_get(&m, "missing") == NULL);
	TAU_CHECK_INT_EQ(tau_map_remove(&m, "missing"), 0);
	TAU_CHECK_INT_EQ(tau_map_remove(&m, "a"), 1);
	TAU_CHECK(tau_map_get(&m, "a") == NULL);
	TAU_CHECK_INT_EQ(tau_map_len(&m), 0);
	tau_map_free(&m);
}

static void test_key_copy(void) {
	tau_map m;
	tau_err err;
	char key[] = "copy";
	int value = 7;

	tau_map_init(&m);
	TAU_CHECK_INT_EQ(tau_map_put(&m, key, &value, &err), TAU_OK);
	key[0] = 'X';
	TAU_CHECK(tau_map_get(&m, "copy") == &value);
	TAU_CHECK(tau_map_get(&m, "Xopy") == NULL);
	tau_map_free(&m);
}

static void test_many(void) {
	tau_map m;
	tau_err err;
	int values[500];
	char key[32];
	int i;

	tau_map_init(&m);
	for (i = 0; i < 500; i++) {
		values[i] = i;
		(void)snprintf(key, sizeof(key), "key-%d", i);
		TAU_CHECK_INT_EQ(tau_map_put(&m, key, &values[i], &err), TAU_OK);
	}
	TAU_CHECK_INT_EQ(tau_map_len(&m), 500);
	for (i = 0; i < 500; i++) {
		(void)snprintf(key, sizeof(key), "key-%d", i);
		TAU_CHECK(tau_map_get(&m, key) == &values[i]);
	}
	for (i = 0; i < 500; i += 2) {
		(void)snprintf(key, sizeof(key), "key-%d", i);
		TAU_CHECK_INT_EQ(tau_map_remove(&m, key), 1);
	}
	TAU_CHECK_INT_EQ(tau_map_len(&m), 250);
	for (i = 1; i < 500; i += 2) {
		(void)snprintf(key, sizeof(key), "key-%d", i);
		TAU_CHECK(tau_map_get(&m, key) == &values[i]);
	}
	tau_map_free(&m);
}

int main(void) {
	test_put_get();
	test_key_copy();
	test_many();
	TAU_TEST_REPORT("test_map");
}
