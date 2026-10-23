#include "core/base64.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const char base64_alphabet[] =
	"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int base64_value(unsigned char c) {
	if (c >= 'A' && c <= 'Z') {
		return (int)(c - 'A');
	}
	if (c >= 'a' && c <= 'z') {
		return (int)(c - 'a') + 26;
	}
	if (c >= '0' && c <= '9') {
		return (int)(c - '0') + 52;
	}
	if (c == '+') {
		return 62;
	}
	if (c == '/') {
		return 63;
	}
	return -1;
}

static int base64_is_space(unsigned char c) {
	return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

int tau_base64_encode(const void *data, size_t len, tau_str *out, tau_err *err) {
	const unsigned char *bytes = (const unsigned char *)data;
	size_t offset;
	int rc = TAU_OK;

	if (out == NULL || (data == NULL && len != 0)) {
		tau_err_set(err, TAU_ERR_INVALID, "base64", "invalid encode parameters");
		return TAU_ERR_INVALID;
	}
	if (len > ((size_t)-1) - 2) {
		tau_err_set(err, TAU_ERR_NOMEM, "base64", "input is too large");
		return TAU_ERR_NOMEM;
	}
	tau_str_clear(out);
	for (offset = 0; offset < len; offset += 3) {
		size_t remaining = len - offset;
		unsigned int b0 = bytes[offset];
		unsigned int b1 = remaining > 1 ? bytes[offset + 1] : 0;
		unsigned int b2 = remaining > 2 ? bytes[offset + 2] : 0;
		char quad[4];

		quad[0] = base64_alphabet[b0 >> 2];
		quad[1] = base64_alphabet[((b0 & 0x03u) << 4) | (b1 >> 4)];
		quad[2] = remaining > 1 ? base64_alphabet[((b1 & 0x0fu) << 2) | (b2 >> 6)] : '=';
		quad[3] = remaining > 2 ? base64_alphabet[b2 & 0x3fu] : '=';
		rc = tau_str_append(out, quad, 4, err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	return TAU_OK;
}

int tau_base64_decode(const char *text, size_t len, tau_buf *out, tau_err *err) {
	int *values;
	size_t count = 0;
	size_t i;
	size_t output_len;
	size_t padding = 0;
	size_t offset = 0;

	if (out == NULL || (text == NULL && len != 0)) {
		tau_err_set(err, TAU_ERR_INVALID, "base64", "invalid decode parameters");
		return TAU_ERR_INVALID;
	}
	tau_buf_clear(out);
	if (len == 0) {
		return TAU_OK;
	}
	if (len > ((size_t)-1) / sizeof(*values)) {
		tau_err_set(err, TAU_ERR_NOMEM, "base64", "input is too large");
		return TAU_ERR_NOMEM;
	}
	values = (int *)malloc(len * sizeof(*values));
	if (values == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "base64", "out of memory decoding");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char)text[i];
		int value;

		if (base64_is_space(c)) {
			continue;
		}
		if (c == '=') {
			values[count++] = -1;
			continue;
		}
		value = base64_value(c);
		if (value < 0) {
			free(values);
			tau_err_set(err, TAU_ERR_PARSE, "base64", "invalid character at byte %zu", i);
			return TAU_ERR_PARSE;
		}
		values[count++] = value;
	}
	if (count == 0) {
		free(values);
		return TAU_OK;
	}
	if (count % 4 == 1) {
		free(values);
		tau_err_set(err, TAU_ERR_PARSE, "base64", "invalid length");
		return TAU_ERR_PARSE;
	}
	if (count >= 2 && values[count - 1] == -1) {
		padding++;
	}
	if (count >= 2 && values[count - 2] == -1) {
		padding++;
	}
	if (padding > 2) {
		free(values);
		tau_err_set(err, TAU_ERR_PARSE, "base64", "too much padding");
		return TAU_ERR_PARSE;
	}
	for (i = 0; i < count - padding; i++) {
		if (values[i] == -1) {
			free(values);
			tau_err_set(err, TAU_ERR_PARSE, "base64", "padding in the middle");
			return TAU_ERR_PARSE;
		}
	}
	if (count / 4 > ((size_t)-1) / 3) {
		free(values);
		tau_err_set(err, TAU_ERR_NOMEM, "base64", "output is too large");
		return TAU_ERR_NOMEM;
	}
	if (count % 4 != 0) {
		if (padding != 0) {
			free(values);
			tau_err_set(err, TAU_ERR_PARSE, "base64", "invalid padding");
			return TAU_ERR_PARSE;
		}
		output_len = (count / 4) * 3 + (count % 4) - 1;
	} else {
		output_len = (count / 4) * 3 - padding;
	}
	if (output_len > ((size_t)-1) - 1) {
		free(values);
		tau_err_set(err, TAU_ERR_NOMEM, "base64", "output is too large");
		return TAU_ERR_NOMEM;
	}
	if (tau_buf_reserve(out, output_len, err) != TAU_OK) {
		int rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		free(values);
		return rc;
	}
	for (i = 0; i + 4 <= count; i += 4) {
		int v0 = values[i];
		int v1 = values[i + 1];
		int v2 = values[i + 2];
		int v3 = values[i + 3];
		uint32_t triple;
		size_t last_padding = (i + 4 == count) ? padding : 0;

		if (v0 < 0 || v1 < 0 || (v2 < 0 && last_padding < 2) || (v3 < 0 && last_padding < 1)) {
			free(values);
			tau_err_set(err, TAU_ERR_PARSE, "base64", "invalid padding");
			return TAU_ERR_PARSE;
		}
		triple = ((uint32_t)v0 << 18) | ((uint32_t)v1 << 12) |
				 ((uint32_t)(v2 < 0 ? 0 : v2) << 6) | (uint32_t)(v3 < 0 ? 0 : v3);
		out->data[offset++] = (unsigned char)((triple >> 16) & 0xffu);
		if (last_padding < 2) {
			out->data[offset++] = (unsigned char)((triple >> 8) & 0xffu);
		}
		if (last_padding < 1) {
			out->data[offset++] = (unsigned char)(triple & 0xffu);
		}
	}
	if (count % 4 != 0) {
		int v0 = values[i];
		int v1 = values[i + 1];
		uint32_t triple = ((uint32_t)v0 << 18) | ((uint32_t)v1 << 12);

		out->data[offset++] = (unsigned char)((triple >> 16) & 0xffu);
		if (count % 4 == 3) {
			triple |= (uint32_t)values[i + 2] << 6;
			out->data[offset++] = (unsigned char)((triple >> 8) & 0xffu);
		}
	}
	out->len = offset;
	free(values);
	return TAU_OK;
}
