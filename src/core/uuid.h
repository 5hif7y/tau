#ifndef TAU_CORE_UUID_H
#define TAU_CORE_UUID_H

#include <stddef.h>

#include "core/err.h"

typedef struct {
	unsigned char bytes[16];
} tau_uuid;

int tau_uuid_v4(tau_uuid *uuid, tau_err *err);
int tau_uuid_parse(const char *text, tau_uuid *uuid);
void tau_uuid_format(const tau_uuid *uuid, char out[37]);
int tau_uuid_v4_string(char out[37], tau_err *err);

#endif
