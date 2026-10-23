#include "core/arena.h"
#include "test.h"

#include <stdint.h>
#include <string.h>

static void test_alloc(void) {
	tau_arena arena;
	tau_err err;
	unsigned char *a;
	unsigned char *b;
	char *copy;
	size_t i;

	tau_arena_init(&arena, 256);
	a = (unsigned char *)tau_arena_alloc(&arena, 10, &err);
	b = (unsigned char *)tau_arena_alloc(&arena, 300, &err);
	TAU_CHECK(a != NULL);
	TAU_CHECK(b != NULL);
	TAU_CHECK_INT_EQ((uintptr_t)a % 16, 0);
	TAU_CHECK_INT_EQ((uintptr_t)b % 16, 0);
	for (i = 0; i < 10; i++) {
		a[i] = (unsigned char)i;
	}
	for (i = 0; i < 300; i++) {
		b[i] = (unsigned char)(i & 0xff);
	}
	copy = tau_arena_strdup(&arena, "arena-string", &err);
	TAU_CHECK(copy != NULL);
	TAU_CHECK_STR_EQ(copy, "arena-string");
	TAU_CHECK_INT_EQ(a[9], 9);
	TAU_CHECK_INT_EQ(b[299], (unsigned char)(299 & 0xff));
	tau_arena_free(&arena);
}

static void test_reset(void) {
	tau_arena arena;
	tau_err err;
	void *first;
	void *second;

	tau_arena_init(&arena, 128);
	first = tau_arena_alloc(&arena, 32, &err);
	TAU_CHECK(first != NULL);
	tau_arena_reset(&arena);
	second = tau_arena_alloc(&arena, 32, &err);
	TAU_CHECK(second != NULL);
	TAU_CHECK(first == second);
	tau_arena_free(&arena);
}

static void test_invalid(void) {
	tau_arena arena;
	tau_err err;

	tau_arena_init(&arena, 0);
	TAU_CHECK(tau_arena_alloc(NULL, 1, &err) == NULL);
	TAU_CHECK(tau_arena_strdup(&arena, NULL, &err) == NULL);
	tau_arena_free(&arena);
}

int main(void) {
	test_alloc();
	test_reset();
	test_invalid();
	TAU_TEST_REPORT("test_arena");
}
