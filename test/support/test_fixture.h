#ifndef TAU_TEST_FIXTURE_H
#define TAU_TEST_FIXTURE_H

#include <stddef.h>

#include "core/err.h"

/*
 * Loads a file from test/fixtures. `data` is NUL-terminated for convenience but
 * callers must use `len` for wire payloads. Free with free().
 */
int tau_test_fixture_load(const char *name, char **data, size_t *len, tau_err *err);

#endif
