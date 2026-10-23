#include "core/utf8.h"

#include <stdint.h>

#include "utf8proc.h"

bool tau_utf8_valid(const char *data, size_t len) {
	size_t offset = 0;

	if (data == NULL) {
		return len == 0;
	}
	while (offset < len) {
		utf8proc_int32_t codepoint = 0;
		utf8proc_ssize_t step = utf8proc_iterate((const utf8proc_uint8_t *)data + offset,
												 (utf8proc_ssize_t)(len - offset), &codepoint);
		if (step <= 0) {
			return false;
		}
		offset += (size_t)step;
	}
	return true;
}

int tau_utf8_decode(const char *data, size_t len, uint32_t *codepoint, size_t *consumed) {
	utf8proc_int32_t value = 0;
	utf8proc_ssize_t step;

	if (data == NULL || codepoint == NULL || consumed == NULL) {
		return TAU_ERR_INVALID;
	}
	step = utf8proc_iterate((const utf8proc_uint8_t *)data, (utf8proc_ssize_t)len, &value);
	if (step <= 0) {
		return TAU_ERR_UTF8;
	}
	*codepoint = (uint32_t)value;
	*consumed = (size_t)step;
	return TAU_OK;
}

int tau_utf8_count(const char *data, size_t len, size_t *count, tau_err *err) {
	size_t offset = 0;
	size_t total = 0;

	if (count == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "utf8", "null output");
		return TAU_ERR_INVALID;
	}
	if (data == NULL) {
		*count = 0;
		return TAU_OK;
	}
	while (offset < len) {
		utf8proc_int32_t codepoint = 0;
		utf8proc_ssize_t step = utf8proc_iterate((const utf8proc_uint8_t *)data + offset,
												 (utf8proc_ssize_t)(len - offset), &codepoint);
		if (step <= 0) {
			tau_err_set(err, TAU_ERR_UTF8, "utf8", "invalid sequence at byte %zu", offset);
			return TAU_ERR_UTF8;
		}
		offset += (size_t)step;
		total++;
	}
	*count = total;
	return TAU_OK;
}
