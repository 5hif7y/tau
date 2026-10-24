#include "coding/tools.h"

#include "core/buf.h"
#include "platform/fs.h"
#include "platform/path.h"

#include "yyjson.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const READ_SCHEMA =
	"{\"type\":\"object\",\"properties\":{"
	"\"path\":{\"type\":\"string\",\"description\":\"Path to the file to read (relative or absolute)\"},"
	"\"offset\":{\"type\":\"integer\",\"description\":\"Line number to start reading from (1-indexed)\"},"
	"\"limit\":{\"type\":\"integer\",\"description\":\"Maximum number of lines to read\"}},"
	"\"required\":[\"path\"]}";

static const char *const WRITE_SCHEMA =
	"{\"type\":\"object\",\"properties\":{"
	"\"path\":{\"type\":\"string\",\"description\":\"Path to the file to write (relative or absolute)\"},"
	"\"content\":{\"type\":\"string\",\"description\":\"Content to write to the file\"}},"
	"\"required\":[\"path\",\"content\"]}";

static const char *const READ_DESCRIPTION =
	"Read the contents of a text file. Output is truncated to 2000 lines or 50KB, "
	"whichever is hit first. Use offset/limit for large files.";

static const char *const WRITE_DESCRIPTION =
	"Write content to a file. Creates the file if it does not exist, overwrites it if it "
	"does, and creates parent directories.";

static int result_error(tau_agent_tool_result *result, const char *message, tau_err *err) {
	return tau_agent_tool_result_set_error(result, message, strlen(message), err);
}

static int resolve_path(const tau_coding_tools *tools, const char *path, tau_str *out,
						tau_err *err) {
	tau_str expanded;
	int rc;

	tau_str_init(&expanded);
	rc = tau_path_expand_tilde(path, &expanded, err);
	if (rc == TAU_OK) {
		if (tau_path_is_absolute(expanded.data)) {
			rc = tau_path_normalize(expanded.data, out, err);
		} else {
			rc = tau_path_join(out, tools->cwd.data != NULL ? tools->cwd.data : ".",
							   expanded.data, err);
		}
	}
	tau_str_free(&expanded);
	return rc;
}

static int parse_string(yyjson_val *root, const char *key, const char **out,
						size_t *out_len) {
	yyjson_val *value = yyjson_obj_get(root, key);

	if (value == NULL || !yyjson_is_str(value)) {
		return TAU_ERR_INVALID;
	}
	*out = yyjson_get_str(value);
	if (out_len != NULL) {
		*out_len = yyjson_get_len(value);
	}
	return TAU_OK;
}

static size_t count_lines(const unsigned char *data, size_t len) {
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

static bool line_bounds(const unsigned char *data, size_t len, size_t index, size_t *start,
						size_t *end) {
	size_t current = 0;
	size_t i;
	size_t line_start = 0;

	for (i = 0; i < len; i++) {
		if (current == index && data[i] == '\n') {
			*start = line_start;
			*end = i;
			return true;
		}
		if (data[i] == '\n') {
			current++;
			line_start = i + 1;
		}
	}
	if (current == index) {
		*start = line_start;
		*end = len;
		return true;
	}
	return false;
}

static void format_size(size_t bytes, char *out, size_t cap) {
	if (bytes < 1024) {
		(void)snprintf(out, cap, "%zuB", bytes);
	} else if (bytes < 1024 * 1024) {
		(void)snprintf(out, cap, "%.1fKB", (double)bytes / 1024.0);
	} else {
		(void)snprintf(out, cap, "%.1fMB", (double)bytes / (1024.0 * 1024.0));
	}
}

static int read_execute(tau_agent *agent, const tau_agent_tool_call *call,
						tau_agent_tool_result *result, void *userdata, tau_err *err) {
	const tau_coding_tools *tools = (const tau_coding_tools *)userdata;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	yyjson_val *offset_value;
	yyjson_val *limit_value;
	const char *path;
	tau_buf data;
	tau_str resolved;
	tau_str output;
	size_t total_lines;
	size_t total_bytes;
	size_t start_line;
	size_t output_lines = 0;
	size_t output_bytes = 0;
	size_t user_limit = 0;
	bool has_user_limit = false;
	bool stopped = false;
	bool stopped_by_bytes = false;
	bool stopped_by_user_limit = false;
	bool first_line_exceeds = false;
	int rc;

	(void)agent;
	tau_buf_init(&data);
	tau_str_init(&resolved);
	tau_str_init(&output);
	if (call->arguments_json == NULL) {
		return result_error(result, "read requires arguments", err);
	}
	doc = yyjson_read(call->arguments_json, strlen(call->arguments_json), YYJSON_READ_NOFLAG);
	if (doc == NULL) {
		return result_error(result, "invalid read arguments", err);
	}
	root = yyjson_doc_get_root(doc);
	if (root == NULL || !yyjson_is_obj(root)) {
		yyjson_doc_free(doc);
		return result_error(result, "read arguments must be an object", err);
	}
	rc = parse_string(root, "path", &path, NULL);
	if (rc != TAU_OK) {
		yyjson_doc_free(doc);
		return result_error(result, "read requires a path", err);
	}
	start_line = 0;
	offset_value = yyjson_obj_get(root, "offset");
	if (offset_value != NULL && yyjson_is_int(offset_value)) {
		int64_t offset = yyjson_get_sint(offset_value);

		if (offset > 1) {
			start_line = (size_t)(offset - 1);
		}
	}
	limit_value = yyjson_obj_get(root, "limit");
	if (limit_value != NULL && yyjson_is_int(limit_value)) {
		int64_t limit = yyjson_get_sint(limit_value);

		if (limit >= 0) {
			has_user_limit = true;
			user_limit = (size_t)limit;
		}
	}
	rc = resolve_path(tools, path, &resolved, err);
	if (rc != TAU_OK) {
		yyjson_doc_free(doc);
		goto done;
	}
	rc = tau_fs_read_file(resolved.data, &data, err);
	if (rc != TAU_OK) {
		yyjson_doc_free(doc);
		goto done;
	}
	total_bytes = data.len;
	total_lines = count_lines(data.data, data.len);
	if (start_line >= total_lines && total_lines != 0) {
		char message[160];

		(void)snprintf(message, sizeof(message), "Offset %zu is beyond end of file (%zu lines total)",
					   start_line + 1, total_lines);
		yyjson_doc_free(doc);
		rc = result_error(result, message, err);
		goto done;
	}
	if (total_lines == 0 && start_line != 0) {
		yyjson_doc_free(doc);
		rc = result_error(result, "Offset is beyond end of file (0 lines total)", err);
		goto done;
	}
	if (data.len != 0 && memchr(data.data, '\0', data.len) != NULL) {
		yyjson_doc_free(doc);
		rc = result_error(result, "binary files are not supported by read", err);
		goto done;
	}
	while (start_line + output_lines < total_lines) {
		size_t line_start;
		size_t line_end;
		size_t line_len;
		size_t needed;

		if (tools->max_read_lines != 0 && output_lines >= tools->max_read_lines) {
			stopped = true;
			break;
		}
		if (has_user_limit && output_lines >= user_limit) {
			stopped = start_line + output_lines < total_lines;
			stopped_by_user_limit = stopped;
			break;
		}
		if (!line_bounds(data.data, data.len, start_line + output_lines, &line_start,
						 &line_end)) {
			break;
		}
		line_len = line_end - line_start;
		needed = line_len + (output_lines != 0 ? 1 : 0);
		if (tools->max_read_bytes != 0 && output_bytes + needed > tools->max_read_bytes) {
			if (output_lines == 0) {
				first_line_exceeds = true;
			}
			stopped = true;
			stopped_by_bytes = true;
			break;
		}
		if (output_lines != 0) {
			rc = tau_str_append_cstr(&output, "\n", err);
			if (rc != TAU_OK) {
				yyjson_doc_free(doc);
				goto done;
			}
			output_bytes++;
		}
		rc = tau_str_append(&output, (const char *)data.data + line_start, line_len, err);
		if (rc != TAU_OK) {
			yyjson_doc_free(doc);
			goto done;
		}
		output_bytes += line_len;
		output_lines++;
	}
	if (first_line_exceeds) {
		size_t first_start = 0;
		size_t first_end = 0;
		char size_text[32];
		char limit_text[32];
		char message[256];

		if (line_bounds(data.data, data.len, start_line, &first_start, &first_end)) {
			format_size(first_end - first_start, size_text, sizeof(size_text));
		} else {
			format_size(total_bytes, size_text, sizeof(size_text));
		}
		format_size(tools->max_read_bytes, limit_text, sizeof(limit_text));
		(void)snprintf(message, sizeof(message),
					   "[Line %zu is %s, exceeds the %s limit. Use offset/limit or a smaller file.]",
					   start_line + 1, size_text, limit_text);
		yyjson_doc_free(doc);
		rc = tau_agent_tool_result_set_text(result, message, strlen(message), err);
		goto done;
	}
	if (stopped && output_lines != 0 && !stopped_by_user_limit) {
		char note[192];
		size_t last_line = start_line + output_lines;
		const char *limit = stopped_by_bytes ? " (byte limit)" : "";

		(void)snprintf(note, sizeof(note),
					   "\n\n[Showing lines %zu-%zu of %zu%s. Use offset=%zu to continue.]",
					   start_line + 1, last_line, total_lines, limit, last_line + 1);
		rc = tau_str_append_cstr(&output, note, err);
		if (rc != TAU_OK) {
			yyjson_doc_free(doc);
			goto done;
		}
	} else if (has_user_limit && start_line + output_lines < total_lines) {
		char note[128];
		size_t remaining = total_lines - (start_line + output_lines);

		(void)snprintf(note, sizeof(note),
					   "\n\n[%zu more lines in file. Use offset=%zu to continue.]", remaining,
					   start_line + output_lines + 1);
		rc = tau_str_append_cstr(&output, note, err);
		if (rc != TAU_OK) {
			yyjson_doc_free(doc);
			goto done;
		}
	}
	yyjson_doc_free(doc);
	rc = tau_agent_tool_result_set_text(result, output.data != NULL ? output.data : "",
										output.len, err);
done:
	tau_str_free(&output);
	tau_str_free(&resolved);
	tau_buf_free(&data);
	return rc;
}

static int write_execute(tau_agent *agent, const tau_agent_tool_call *call,
						 tau_agent_tool_result *result, void *userdata, tau_err *err) {
	const tau_coding_tools *tools = (const tau_coding_tools *)userdata;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	const char *path;
	const char *content;
	size_t content_len;
	tau_str resolved;
	tau_str dir;
	tau_str message;
	int rc;

	(void)agent;
	tau_str_init(&resolved);
	tau_str_init(&dir);
	tau_str_init(&message);
	if (call->arguments_json == NULL) {
		return result_error(result, "write requires arguments", err);
	}
	doc = yyjson_read(call->arguments_json, strlen(call->arguments_json), YYJSON_READ_NOFLAG);
	if (doc == NULL) {
		return result_error(result, "invalid write arguments", err);
	}
	root = yyjson_doc_get_root(doc);
	if (root == NULL || !yyjson_is_obj(root)) {
		yyjson_doc_free(doc);
		return result_error(result, "write arguments must be an object", err);
	}
	rc = parse_string(root, "path", &path, NULL);
	if (rc == TAU_OK) {
		rc = parse_string(root, "content", &content, &content_len);
	}
	if (rc != TAU_OK) {
		yyjson_doc_free(doc);
		return result_error(result, "write requires path and content", err);
	}
	rc = resolve_path(tools, path, &resolved, err);
	if (rc != TAU_OK) {
		yyjson_doc_free(doc);
		goto done;
	}
	rc = tau_path_dirname(resolved.data, &dir, err);
	if (rc != TAU_OK) {
		yyjson_doc_free(doc);
		goto done;
	}
	rc = tau_fs_mkdir_p(dir.data, err);
	if (rc != TAU_OK) {
		yyjson_doc_free(doc);
		goto done;
	}
	rc = tau_fs_write_file(resolved.data, content, content_len, err);
	if (rc != TAU_OK) {
		yyjson_doc_free(doc);
		goto done;
	}
	rc = tau_str_append_cstr(&message, "Successfully wrote to ", err);
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&message, path, err);
	}
	yyjson_doc_free(doc);
	if (rc == TAU_OK) {
		rc = tau_agent_tool_result_set_text(result, message.data, message.len, err);
	}
done:
	tau_str_free(&message);
	tau_str_free(&dir);
	tau_str_free(&resolved);
	return rc;
}

void tau_coding_tools_init(tau_coding_tools *tools) {
	if (tools == NULL) {
		return;
	}
	memset(tools, 0, sizeof(*tools));
	tau_str_init(&tools->cwd);
	tools->max_read_lines = TAU_CODING_DEFAULT_MAX_LINES;
	tools->max_read_bytes = TAU_CODING_DEFAULT_MAX_BYTES;
}

void tau_coding_tools_free(tau_coding_tools *tools) {
	if (tools == NULL) {
		return;
	}
	tau_str_free(&tools->cwd);
	memset(tools, 0, sizeof(*tools));
}

int tau_coding_tools_set_cwd(tau_coding_tools *tools, const char *cwd, tau_err *err) {
	if (tools == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "coding", "null toolset");
		return TAU_ERR_INVALID;
	}
	return tau_path_normalize(cwd != NULL && cwd[0] != '\0' ? cwd : ".", &tools->cwd, err);
}

void tau_coding_tools_set_read_limits(tau_coding_tools *tools, size_t max_lines,
									  size_t max_bytes) {
	if (tools == NULL) {
		return;
	}
	tools->max_read_lines = max_lines != 0 ? max_lines : TAU_CODING_DEFAULT_MAX_LINES;
	tools->max_read_bytes = max_bytes != 0 ? max_bytes : TAU_CODING_DEFAULT_MAX_BYTES;
}

int tau_coding_tools_make(tau_coding_tools *tools, tau_agent_tool *out, size_t cap,
						  size_t *out_len, tau_err *err) {
	if (tools == NULL || out == NULL || out_len == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "coding", "null toolset or output");
		return TAU_ERR_INVALID;
	}
	if (cap < 2) {
		tau_err_set(err, TAU_ERR_INVALID, "coding", "need room for read and write tools");
		return TAU_ERR_INVALID;
	}
	out[0] = (tau_agent_tool){
		.name = "read",
		.description = READ_DESCRIPTION,
		.parameters_json = READ_SCHEMA,
		.execution_mode = TAU_AGENT_TOOL_EXEC_INHERIT,
		.execute = read_execute,
		.userdata = tools,
		.prepare_arguments = NULL,
	};
	out[1] = (tau_agent_tool){
		.name = "write",
		.description = WRITE_DESCRIPTION,
		.parameters_json = WRITE_SCHEMA,
		.execution_mode = TAU_AGENT_TOOL_EXEC_INHERIT,
		.execute = write_execute,
		.userdata = tools,
		.prepare_arguments = NULL,
	};
	*out_len = 2;
	return TAU_OK;
}
