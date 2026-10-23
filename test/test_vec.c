#include "core/vec.h"
#include "test.h"

static void test_push_at(void) {
	tau_vec v;
	tau_err err;
	int i;

	TAU_CHECK_INT_EQ(tau_vec_init(&v, sizeof(int), &err), TAU_OK);
	for (i = 0; i < 1000; i++) {
		int *slot = (int *)tau_vec_push(&v, &err);
		TAU_CHECK(slot != NULL);
		if (slot != NULL) {
			*slot = i * 3;
		}
	}
	TAU_CHECK_INT_EQ(tau_vec_len(&v), 1000);
	TAU_CHECK_INT_EQ(*(int *)tau_vec_at(&v, 0), 0);
	TAU_CHECK_INT_EQ(*(int *)tau_vec_at(&v, 999), 2997);
	TAU_CHECK(tau_vec_at(&v, 1000) == NULL);
	tau_vec_clear(&v);
	TAU_CHECK_INT_EQ(tau_vec_len(&v), 0);
	tau_vec_free(&v);
}

static void test_reserve(void) {
	tau_vec v;
	tau_err err;

	TAU_CHECK_INT_EQ(tau_vec_init(&v, sizeof(double), &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_vec_reserve(&v, 100, &err), TAU_OK);
	TAU_CHECK(v.cap >= 100);
	TAU_CHECK_INT_EQ(tau_vec_len(&v), 0);
	tau_vec_free(&v);
}

static void test_invalid(void) {
	tau_vec v;
	tau_err err;

	TAU_CHECK_INT_EQ(tau_vec_init(&v, 0, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_vec_init(NULL, sizeof(int), &err), TAU_ERR_INVALID);
}

int main(void) {
	test_push_at();
	test_reserve();
	test_invalid();
	TAU_TEST_REPORT("test_vec");
}
