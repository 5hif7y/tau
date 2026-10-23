#ifndef TAU_PLATFORM_RANDOM_H
#define TAU_PLATFORM_RANDOM_H

#include <stddef.h>

#include "core/err.h"

int tau_random_bytes(void *buffer, size_t len, tau_err *err);

#endif
