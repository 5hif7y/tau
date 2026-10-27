#include "coding/bash_exec.h"

#include "core/buf.h"
#include "core/str.h"
#include "core/utf8.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "platform/proc.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define TAU_BASH_MAX_LINES 2000
#define TAU_BASH_MAX_BYTES (50u * 1024u)
#define TAU_UTF8_REPLACEMENT "\xEF\xBF\xBD"

typedef struct {
	tau_buf pending;
	tau_str rolling;
	tau_str prefix;
	tau_str temp_dir;
	tau_str temp_path;
	size_t total_bytes;
	size_t newlines;
	bool last_was_newline;
	bool truncated;
	bool temp_created;
	bool temp_failed;
	const tau_bash_options *options;
	tau_err *err;
} bash_stream;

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

static size_t stream_line_count(const bash_stream *stream) {
	if (stream->total_bytes == 0) {
		return 0;
	}
	return stream->newlines + (stream->last_was_newline ? 0 : 1);
}

static void bash_stream_free(bash_stream *stream) {
	tau_buf_free(&stream->pending);
	tau_str_free(&stream->rolling);
	tau_str_free(&stream->prefix);
	tau_str_free(&stream->temp_dir);
	tau_str_free(&stream->temp_path);
}

static void stream_create_temp(bash_stream *stream) {
	tau_err local_err;
	const char *prefix = stream->prefix.data != NULL ? stream->prefix.data : "";
	int rc;

	tau_err_clear(&local_err);
	rc = tau_fs_temp_dir(&stream->temp_dir, &local_err);
	if (rc == TAU_OK) {
		rc = tau_path_join(&stream->temp_path, tau_str_cstr(&stream->temp_dir),
						   "output.log", &local_err);
	}
	if (rc == TAU_OK) {
		rc = tau_fs_write_file_mode(tau_str_cstr(&stream->temp_path), prefix,
									stream->prefix.len, 0600, &local_err);
	}
	if (rc == TAU_OK) {
		stream->temp_created = true;
		tau_str_free(&stream->prefix);
		return;
	}
	/* A missing full-output file must not hide the command result. */
	stream->temp_failed = true;
	tau_str_free(&stream->prefix);
	tau_str_free(&stream->temp_dir);
	tau_str_free(&stream->temp_path);
}

static void stream_append_temp(bash_stream *stream, const char *data, size_t len) {
	tau_err local_err;

	if (len == 0) {
		return;
	}
	tau_err_clear(&local_err);
	if (tau_fs_append_file(tau_str_cstr(&stream->temp_path), data, len, &local_err) != TAU_OK) {
		stream->temp_failed = true;
		stream->temp_created = false;
		tau_str_free(&stream->temp_dir);
		tau_str_free(&stream->temp_path);
	}
}

static int stream_emit(bash_stream *stream, const char *data, size_t len) {
	size_t start;
	size_t i;
	int rc;

	if (len == 0) {
		return TAU_OK;
	}
	stream->total_bytes += len;
	for (i = 0; i < len; i++) {
		if (data[i] == '\n') {
			stream->newlines++;
		}
	}
	stream->last_was_newline = data[len - 1] == '\n';
	rc = tau_str_append(&stream->rolling, data, len, stream->err);
	if (rc != TAU_OK) {
		return rc;
	}
	start = tail_start(tau_str_cstr(&stream->rolling), stream->rolling.len);
	if (start != 0) {
		stream->truncated = true;
		memmove(stream->rolling.data, stream->rolling.data + start,
				stream->rolling.len - start);
		stream->rolling.len -= start;
		stream->rolling.data[stream->rolling.len] = '\0';
	}
	if (!stream->temp_created && !stream->temp_failed) {
		rc = tau_str_append(&stream->prefix, data, len, stream->err);
		if (rc != TAU_OK) {
			return rc;
		}
		if (stream->total_bytes > TAU_BASH_MAX_BYTES ||
			stream_line_count(stream) > TAU_BASH_MAX_LINES) {
			stream_create_temp(stream);
		}
	} else if (stream->temp_created) {
		stream_append_temp(stream, data, len);
	}
	if (stream->options != NULL && stream->options->on_output != NULL) {
		rc = stream->options->on_output(data, len, stream->options->on_output_ctx);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	return TAU_OK;
}

static int stream_feed(bash_stream *stream, const void *data, size_t len, bool final) {
	tau_str clean;
	size_t i = 0;
	int rc = TAU_OK;

	if (len != 0) {
		rc = tau_buf_append(&stream->pending, data, len, stream->err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	tau_str_init(&clean);
	while (i < stream->pending.len) {
		const unsigned char *bytes = stream->pending.data;
		size_t skip = ansi_sequence_len(bytes, stream->pending.len, i);

		if (skip != 0) {
			i += skip;
			continue;
		}
		if (bytes[i] == 0x1B || bytes[i] == 0x9B) {
			if (!final) {
				break;
			}
			i = stream->pending.len;
			break;
		}
		if (bytes[i] == '\r') {
			i++;
			continue;
		}
		if (control_byte(bytes[i])) {
			i++;
			continue;
		}
		if (bytes[i] < 0x80) {
			char byte = (char)bytes[i];

			rc = tau_str_append(&clean, &byte, 1, stream->err);
			if (rc != TAU_OK) {
				goto done;
			}
			i++;
			continue;
		}
		{
			uint32_t codepoint = 0;
			size_t consumed = 0;

			if (tau_utf8_decode((const char *)bytes + i, stream->pending.len - i,
								&codepoint, &consumed) == TAU_OK) {
				if (!(codepoint >= 0xFFF9 && codepoint <= 0xFFFB)) {
					rc = tau_str_append(&clean, (const char *)bytes + i, consumed,
										stream->err);
					if (rc != TAU_OK) {
						goto done;
					}
				}
				i += consumed;
			} else {
				if (!final) {
					break;
				}
				rc = tau_str_append(&clean, TAU_UTF8_REPLACEMENT,
									sizeof(TAU_UTF8_REPLACEMENT) - 1, stream->err);
				if (rc != TAU_OK) {
					goto done;
				}
				i++;
			}
		}
	}
	if (i != 0) {
		tau_buf_consume(&stream->pending, i);
	}
	rc = stream_emit(stream, clean.data != NULL ? clean.data : "", clean.len);
done:
	tau_str_free(&clean);
	return rc;
}

static int bash_proc_output(const void *data, size_t len, void *ctx) {
	return stream_feed((bash_stream *)ctx, data, len, false);
}

static bool bash_should_abort(void *ctx) {
	const tau_bash_options *options = (const tau_bash_options *)ctx;

	return options != NULL && options->should_abort != NULL &&
		   options->should_abort(options->should_abort_ctx);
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

int tau_bash_execute_ex(const char *command, const char *cwd, const tau_bash_options *options,
						tau_bash_result *out, tau_err *err) {
	bash_stream stream;
	tau_bash_options local_options;
	const tau_bash_options *active_options = options;
	tau_bash_options *abort_options = NULL;
	int exit_code = -1;
	bool cancelled = false;
	int rc;

	if (options != NULL) {
		local_options = *options;
		active_options = &local_options;
		abort_options = &local_options;
	}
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
	memset(&stream, 0, sizeof(stream));
	tau_buf_init(&stream.pending);
	tau_str_init(&stream.rolling);
	tau_str_init(&stream.prefix);
	tau_str_init(&stream.temp_dir);
	tau_str_init(&stream.temp_path);
	stream.options = active_options;
	stream.err = err;
	rc = tau_proc_run_stream(command, cwd, 0, bash_proc_output, &stream,
							 abort_options != NULL ? bash_should_abort : NULL,
							 abort_options, &exit_code, &cancelled, err);
	if (rc == TAU_OK) {
		rc = stream_feed(&stream, NULL, 0, true);
	}
	if (rc != TAU_OK) {
		goto done;
	}
	out->output = (char *)malloc(stream.rolling.len + 1);
	if (out->output == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "bash", "out of memory storing command output");
		rc = TAU_ERR_NOMEM;
		goto done;
	}
	if (stream.rolling.len != 0) {
		memcpy(out->output, stream.rolling.data, stream.rolling.len);
	}
	out->output[stream.rolling.len] = '\0';
	out->output_len = stream.rolling.len;
	out->exit_code = cancelled ? -1 : exit_code;
	out->has_exit_code = !cancelled;
	out->cancelled = cancelled;
	out->truncated = stream.truncated;
	if (out->truncated && stream.temp_created && !stream.temp_failed) {
		out->full_output_path = strdup(tau_str_cstr(&stream.temp_path));
		if (out->full_output_path == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "bash", "out of memory storing output path");
			rc = TAU_ERR_NOMEM;
			goto done;
		}
	}
done:
	bash_stream_free(&stream);
	if (rc != TAU_OK) {
		tau_bash_result_free(out);
	}
	return rc;
}

int tau_bash_execute(const char *command, const char *cwd, tau_bash_result *out,
					 tau_err *err) {
	return tau_bash_execute_ex(command, cwd, NULL, out, err);
}
