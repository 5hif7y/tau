#include "core/uuid.h"

#include <string.h>

#include "platform/random.h"

static int hex_value(char c) {
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

int tau_uuid_v4(tau_uuid *uuid, tau_err *err) {
	if (uuid == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "uuid", "null output");
		return TAU_ERR_INVALID;
	}
	if (tau_random_bytes(uuid->bytes, sizeof(uuid->bytes), err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_IO;
	}
	uuid->bytes[6] = (unsigned char)((uuid->bytes[6] & 0x0fu) | 0x40u);
	uuid->bytes[8] = (unsigned char)((uuid->bytes[8] & 0x3fu) | 0x80u);
	return TAU_OK;
}

int tau_uuid_parse(const char *text, tau_uuid *uuid) {
	size_t i;
	size_t byte = 0;

	if (text == NULL || uuid == NULL || strlen(text) != 36) {
		return TAU_ERR_PARSE;
	}
	for (i = 0; i < 36; i++) {
		int high;
		int low;

		if (i == 8 || i == 13 || i == 18 || i == 23) {
			if (text[i] != '-') {
				return TAU_ERR_PARSE;
			}
			continue;
		}
		high = hex_value(text[i]);
		i++;
		low = hex_value(text[i]);
		if (high < 0 || low < 0) {
			return TAU_ERR_PARSE;
		}
		uuid->bytes[byte++] = (unsigned char)((high << 4) | low);
	}
	return TAU_OK;
}

void tau_uuid_format(const tau_uuid *uuid, char out[37]) {
	static const char hex[] = "0123456789abcdef";
	size_t i;
	size_t offset = 0;

	if (uuid == NULL || out == NULL) {
		return;
	}
	for (i = 0; i < 16; i++) {
		if (i == 4 || i == 6 || i == 8 || i == 10) {
			out[offset++] = '-';
		}
		out[offset++] = hex[uuid->bytes[i] >> 4];
		out[offset++] = hex[uuid->bytes[i] & 0x0fu];
	}
	out[offset] = '\0';
}

int tau_uuid_v4_string(char out[37], tau_err *err) {
	tau_uuid uuid;

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "uuid", "null output");
		return TAU_ERR_INVALID;
	}
	if (tau_uuid_v4(&uuid, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_IO;
	}
	tau_uuid_format(&uuid, out);
	return TAU_OK;
}
