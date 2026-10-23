#ifndef TAU_TEST_H
#define TAU_TEST_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tau_test_failures = 0;
static int tau_test_checks = 0;

#define TAU_CHECK(condition)                                                                       \
	do {                                                                                           \
		tau_test_checks++;                                                                         \
		if (!(condition)) {                                                                        \
			fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition);          \
			tau_test_failures++;                                                                   \
		}                                                                                          \
	} while (0)

#define TAU_CHECK_STR_EQ(actual, expected)                                                         \
	do {                                                                                           \
		const char *tau_actual_ = (actual);                                                        \
		const char *tau_expected_ = (expected);                                                    \
		tau_test_checks++;                                                                         \
		if (tau_actual_ == NULL || tau_expected_ == NULL || strcmp(tau_actual_, tau_expected_) != 0) { \
			fprintf(stderr, "%s:%d: string mismatch\n  actual:   %s\n  expected: %s\n", __FILE__,  \
					__LINE__, tau_actual_ != NULL ? tau_actual_ : "(null)",                         \
					tau_expected_ != NULL ? tau_expected_ : "(null)");                             \
			tau_test_failures++;                                                                   \
		}                                                                                          \
	} while (0)

#define TAU_CHECK_INT_EQ(actual, expected)                                                         \
	do {                                                                                           \
		long long tau_actual_ = (long long)(actual);                                               \
		long long tau_expected_ = (long long)(expected);                                           \
		tau_test_checks++;                                                                         \
		if (tau_actual_ != tau_expected_) {                                                        \
			fprintf(stderr, "%s:%d: integer mismatch\n  actual:   %lld\n  expected: %lld\n",       \
					__FILE__, __LINE__, tau_actual_, tau_expected_);                               \
			tau_test_failures++;                                                                   \
		}                                                                                          \
	} while (0)

#define TAU_CHECK_MEM_EQ(actual, expected, length)                                                 \
	do {                                                                                           \
		tau_test_checks++;                                                                         \
		if ((length) != 0 && memcmp((actual), (expected), (length)) != 0) {                        \
			fprintf(stderr, "%s:%d: memory mismatch\n", __FILE__, __LINE__);                       \
			tau_test_failures++;                                                                   \
		}                                                                                          \
	} while (0)

#define TAU_TEST_REPORT(name)                                                                      \
	do {                                                                                           \
		if (tau_test_failures != 0) {                                                              \
			fprintf(stderr, "%s: %d of %d checks failed\n", name, tau_test_failures, tau_test_checks); \
			return 1;                                                                              \
		}                                                                                          \
		printf("%s: ok (%d checks)\n", name, tau_test_checks);                                     \
		return 0;                                                                                  \
	} while (0)

#endif
