#include "coding/bash_exec.h"

#include "core/buf.h"
#include "core/str.h"
#include "core/utf8.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "platform/proc.h"

#include <stdlib.h>
#include <string.h>

#define TAU_BASH_MAX_LINES 2000
#define TAU_BASH_MAX_BYTES (50u * 1024u)
#define TAU_UTF8_REPLACEMENT "\xEF\xBF\xBD"

static bool control_byte(unsigned char byte) {
	return (byte <= 0x08) || byte == 0x0B || byte == 0x0C || (byte >= 0x0E && byte <= 0x1F);
}

static bool ansi_final(unsigned char byte) {
	return byte >= 0x40 && byte <= 0x7E;
}

static bool ansi_intermediate(unsigned char byte) {
	return byte == '[' || byte == ']' || byte == '(' || byte == ')' || byte == '#' ||
		   byte == ';' || byte == '?';
}

static bool ansi_param(unsigned char byte) {
	return (byte >= '0' && byte <= '9') || byte == ';' || byte == ':';
}

static size_t ansi_csi_len(const unsigned char *data, size_t len, size_t offset) {
	size_t i = offset + 1;

	while (i < len && ansi_intermediate(data[i])) {
		i++;
	}
	while (i < len && ansi_param(data[i])) {
		i++;
	}
	if (i < len && ansi_final(data[i])) {
		return i - offset + 1;
	}
	return 0;
}

/*
 * Return the length of a complete ANSI escape sequence at offset, or 0 when the
 * bytes there are not a complete sequence. The scanner covers the common CSI,
 * OSC, and 8-bit CSI forms emitted by command-line tools.
 */
static size_t ansi_sequence_len(const unsigned char *data, size_t len, size_t offset) {
	size_t i;

	if (offset >= len) {
		return 0;
	}
	if (data[offset] == 0x9B) {
		return ansi_csi_len(data, len, offset);
	}
	if (data[offset] != 0x1B || offset + 1 >= len) {
		return 0;
	}
	if (data[offset + 1] == ']') {
		for (i = offset + 2; i < len; i++) {
			if (data[i] == 0x07 || data[i] == 0x9C) {
				return i - offset + 1;
			}
			if (data[i] == 0x1B && i + 1 < len && data[i + 1] == '\\') {
				return i - offset + 2;
			}
		}
		return 0;
	}
	return ansi_csi_len(data, len, offset);
}

static int sanitize_output(const tau_buf *raw, tau_str *out, tau_err *err) {
	size_t i = 0;

	while (i < raw->len) {
		size_t skip = ansi_sequence_len(raw->data, raw->len, i);

		if (skip != 0) {
			i += skip;
			continue;
		}
		if (raw->data[i] == '\r') {
			i++;
			continue;
		}
		if (control_byte(raw->data[i])) {
			i++;
			continue;
		}
		if (raw->data[i] < 0x80) {
			char byte = (char)raw->data[i];

			if (tau_str_append(out, &byte, 1, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			i++;
			continue;
		}
		{
			uint32_t codepoint = 0;
			size_t consumed = 0;

			if (tau_utf8_decode((const char *)raw->data + i, raw->len - i, &codepoint,
								&consumed) == TAU_OK) {
				if (!(codepoint >= 0xFFF9 && codepoint <= 0xFFFB)) {
					if (tau_str_append(out, (const char *)raw->data + i, consumed, err) !=
						TAU_OK) {
						return err != NULL ? err->code : TAU_ERR_NOMEM;
					}
				}
				i += consumed;
			} else {
				if (tau_str_append(out, TAU_UTF8_REPLACEMENT,
								   sizeof(TAU_UTF8_REPLACEMENT) - 1, err) != TAU_OK) {
					return err != NULL ? err->code : TAU_ERR_NOMEM;
				}
				i++;
			}
		}
	}
	return TAU_OK;
}

static size_t count_lines(const char *data, size_t len) {
	size_t lines;
	size_t i;

	if (len == 0) {
		return 0;
	}
	lines = 1;
	for (i = 0; i < len; i++) {
		if (data[i] == '\n') {
			lines++;
		}
	}
	if (data[len - 1] == '\n') {
		lines--;
	}
	return lines;
}

static size_t tail_start(const char *data, size_t len) {
	size_t start = 0;
	size_t total_lines;
	size_t skip;
	size_t seen = 0;
	size_t i;

	if (len > TAU_BASH_MAX_BYTES) {
		start = len - TAU_BASH_MAX_BYTES;
		while (start < len && ((unsigned char)data[start] & 0xC0) == 0x80) {
			start++;
		}
	}
	total_lines = count_lines(data, len);
	if (total_lines <= TAU_BASH_MAX_LINES) {
		return start;
	}
	skip = total_lines - TAU_BASH_MAX_LINES;
	for (i = 0; i < len; i++) {
		if (data[i] == '\n') {
			seen++;
			if (seen == skip) {
				i++;
				break;
			}
		}
	}
	if (i > start) {
		start = i;
	}
	return start;
}

static int write_full_output(const tau_str *full, char **out_path, tau_err *err) {
	tau_str dir;
	tau_str path;
	tau_err local_err;
	int rc;

	tau_str_init(&dir);
	tau_str_init(&path);
	tau_err_clear(&local_err);
	*out_path = NULL;
	rc = tau_fs_temp_dir(&dir, &local_err);
	if (rc == TAU_OK) {
		rc = tau_path_join(&path, tau_str_cstr(&dir), "output.log", &local_err);
	}
	if (rc == TAU_OK) {
		rc = tau_fs_write_file_mode(path.data, full->data, full->len, 0600, &local_err);
	}
	if (rc == TAU_OK) {
		*out_path = strdup(path.data);
		if (*out_path == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "bash", "out of memory storing output path");
			rc = TAU_ERR_NOMEM;
		}
	}
	tau_str_free(&dir);
	tau_str_free(&path);
	return rc;
}

void tau_bash_result_init(tau_bash_result *result) {
	if (result != NULL) {
		memset(result, 0, sizeof(*result));
	}
}

void tau_bash_result_free(tau_bash_result *result) {
	if (result == NULL) {
		return;
	}
	free(result->output);
	free(result->full_output_path);
	memset(result, 0, sizeof(*result));
}

int tau_bash_execute(const char *command, const char *cwd, tau_bash_result *out,
					 tau_err *err) {
	tau_buf raw;
	tau_str clean;
	size_t start;
	size_t output_len;
	int exit_code = -1;
	int rc;

	if (out != NULL) {
		tau_bash_result_init(out);
	}
	if (command == NULL || cwd == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "bash", "null command, cwd, or result");
		return TAU_ERR_INVALID;
	}
	if (!tau_fs_is_dir(cwd)) {
		tau_err_set(err, TAU_ERR_INVALID, "bash", "working directory does not exist: %s",
					cwd);
		return TAU_ERR_INVALID;
	}
	tau_buf_init(&raw);
	tau_str_init(&clean);
	rc = tau_proc_run(command, cwd, 0, &raw, &exit_code, err);
	if (rc != TAU_OK) {
		goto done;
	}
	rc = sanitize_output(&raw, &clean, err);
	if (rc != TAU_OK) {
		goto done;
	}
	start = tail_start(tau_str_cstr(&clean), clean.len);
	out->truncated = start != 0;
	output_len = clean.len - start;
	out->output = (char *)malloc(output_len + 1);
	if (out->output == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "bash", "out of memory storing command output");
		rc = TAU_ERR_NOMEM;
		goto done;
	}
	if (output_len != 0) {
		memcpy(out->output, clean.data + start, output_len);
	}
	out->output[output_len] = '\0';
	out->output_len = output_len;
	out->exit_code = exit_code;
	out->has_exit_code = true;
	out->cancelled = false;
	if (out->truncated) {
		tau_err write_err;

		tau_err_clear(&write_err);
		/* A missing temp file must not hide the command result. */
		(void)write_full_output(&clean, &out->full_output_path, &write_err);
	}
done:
	tau_buf_free(&raw);
	tau_str_free(&clean);
	if (rc != TAU_OK) {
		tau_bash_result_free(out);
	}
	return rc;
}
