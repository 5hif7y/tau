#include "coding/tools.h"

#include "core/buf.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "platform/proc.h"

#include "yyjson.h"

#include <regex.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define GREP_MAX_LINE_LENGTH 500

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

static const char *const EDIT_SCHEMA =
	"{\"type\":\"object\",\"properties\":{"
	"\"path\":{\"type\":\"string\",\"description\":\"Path to the file to edit (relative or absolute)\"},"
	"\"edits\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{"
	"\"oldText\":{\"type\":\"string\"},\"newText\":{\"type\":\"string\"}},"
	"\"required\":[\"oldText\",\"newText\"]}}},"
	"\"required\":[\"path\",\"edits\"]}";

static const char *const LS_SCHEMA =
	"{\"type\":\"object\",\"properties\":{"
	"\"path\":{\"type\":\"string\",\"description\":\"Directory to list (default: current directory)\"},"
	"\"limit\":{\"type\":\"integer\",\"description\":\"Maximum number of entries (default: 500)\"}}}";

static const char *const FIND_SCHEMA =
	"{\"type\":\"object\",\"properties\":{"
	"\"pattern\":{\"type\":\"string\",\"description\":\"Glob pattern, e.g. '*.ts' or '**/*.json'\"},"
	"\"path\":{\"type\":\"string\",\"description\":\"Directory to search (default: current directory)\"},"
	"\"limit\":{\"type\":\"integer\",\"description\":\"Maximum number of results (default: 1000)\"}},"
	"\"required\":[\"pattern\"]}";

static const char *const GREP_SCHEMA =
	"{\"type\":\"object\",\"properties\":{"
	"\"pattern\":{\"type\":\"string\",\"description\":\"Search pattern (regex or literal string)\"},"
	"\"path\":{\"type\":\"string\",\"description\":\"Directory or file to search (default: current directory)\"},"
	"\"glob\":{\"type\":\"string\",\"description\":\"Filter files by glob pattern, e.g. '*.ts'\"},"
	"\"ignoreCase\":{\"type\":\"boolean\",\"description\":\"Case-insensitive search (default: false)\"},"
	"\"literal\":{\"type\":\"boolean\",\"description\":\"Treat pattern as literal string (default: false)\"},"
	"\"context\":{\"type\":\"integer\",\"description\":\"Lines before and after each match (default: 0)\"},"
	"\"limit\":{\"type\":\"integer\",\"description\":\"Maximum number of matches (default: 100)\"}},"
	"\"required\":[\"pattern\"]}";

static const char *const BASH_SCHEMA =
	"{\"type\":\"object\",\"properties\":{"
	"\"command\":{\"type\":\"string\",\"description\":\"Shell command to execute\"},"
	"\"timeout\":{\"type\":\"integer\",\"description\":\"Timeout in seconds (optional)\"}},"
	"\"required\":[\"command\"]}";

static const char *const READ_DESCRIPTION =
	"Read the contents of a text file. Output is truncated to 2000 lines or 50KB, "
	"whichever is hit first. Use offset/limit for large files.";

static const char *const WRITE_DESCRIPTION =
	"Write content to a file. Creates the file if it does not exist, overwrites it if it "
	"does, and creates parent directories.";

static const char *const EDIT_DESCRIPTION =
	"Edit a single file using exact text replacement. Every edits[].oldText must match a "
	"unique, non-overlapping region of the original file. Merge nearby changes into one edit.";

static const char *const LS_DESCRIPTION =
	"List directory contents. Entries are sorted alphabetically, directories get a '/' "
	"suffix, and dotfiles are included. Output is truncated to 500 entries or 50KB.";

static const char *const FIND_DESCRIPTION =
	"Search for files by glob pattern. Returns paths relative to the search directory, "
	"skipping .git and node_modules. Output is truncated to 1000 results or 50KB.";

static const char *const GREP_DESCRIPTION =
	"Search file contents for a pattern. Returns matching lines with file paths and line "
	"numbers, skips .git and node_modules, and truncates to 100 matches or 50KB.";

static const char *const BASH_DESCRIPTION =
	"Execute a bash command in the current working directory. Returns combined stdout and "
	"stderr. Output is truncated to the last 2000 lines or 50KB.";

static int result_error(tau_agent_tool_result *result, const char *message, tau_err *err) {
	return tau_agent_tool_result_set_error(result, message, strlen(message), err);
}

static int tool_errorf(tau_agent_tool_result *result, tau_err *err, const char *format, ...) {
	char message[512];
	va_list args;

	va_start(args, format);
	(void)vsnprintf(message, sizeof(message), format, args);
	va_end(args);
	return result_error(result, message, err);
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

typedef struct {
	tau_str old_text;
	tau_str new_text;
	size_t match_index;
	size_t match_len;
} edit_item;

static const char *find_bytes(const char *haystack, size_t haystack_len, const char *needle,
							  size_t needle_len) {
	size_t i;

	if (needle_len == 0 || needle_len > haystack_len) {
		return NULL;
	}
	for (i = 0; i + needle_len <= haystack_len; i++) {
		if (memcmp(haystack + i, needle, needle_len) == 0) {
			return haystack + i;
		}
	}
	return NULL;
}

static size_t count_occurrences(const char *haystack, size_t haystack_len, const char *needle,
								size_t needle_len) {
	size_t count = 0;
	size_t offset = 0;

	if (needle_len == 0) {
		return 0;
	}
	while (offset + needle_len <= haystack_len) {
		const char *match = find_bytes(haystack + offset, haystack_len - offset, needle, needle_len);

		if (match == NULL) {
			break;
		}
		count++;
		offset = (size_t)(match - haystack) + needle_len;
	}
	return count;
}

static int normalize_newlines(const char *text, size_t len, tau_str *out, tau_err *err) {
	size_t i;
	int rc;

	for (i = 0; i < len; i++) {
		if (text[i] == '\r') {
			if (i + 1 < len && text[i + 1] == '\n') {
				i++;
			}
			rc = tau_str_append(out, "\n", 1, err);
		} else {
			rc = tau_str_append(out, text + i, 1, err);
		}
		if (rc != TAU_OK) {
			return rc;
		}
	}
	return TAU_OK;
}

static int edit_item_compare(const void *left, const void *right) {
	const edit_item *a = (const edit_item *)left;
	const edit_item *b = (const edit_item *)right;

	if (a->match_index < b->match_index) {
		return -1;
	}
	if (a->match_index > b->match_index) {
		return 1;
	}
	return 0;
}

static void free_edit_items(edit_item *items, size_t count) {
	size_t i;

	if (items == NULL) {
		return;
	}
	for (i = 0; i < count; i++) {
		tau_str_free(&items[i].old_text);
		tau_str_free(&items[i].new_text);
	}
	free(items);
}

static int dir_entry_compare(const void *left, const void *right) {
	const tau_fs_dir_entry *a = (const tau_fs_dir_entry *)left;
	const tau_fs_dir_entry *b = (const tau_fs_dir_entry *)right;

	return strcasecmp(a->name, b->name);
}

static bool glob_match(const char *pattern, const char *text) {
	if (*pattern == '\0') {
		return *text == '\0';
	}
	if (pattern[0] == '*' && pattern[1] == '*') {
		pattern += 2;
		if (*pattern == '/') {
			const char *cursor;

			pattern++;
			if (glob_match(pattern, text)) {
				return true;
			}
			for (cursor = text; *cursor != '\0'; cursor++) {
				if (*cursor == '/' && glob_match(pattern, cursor + 1)) {
					return true;
				}
			}
			return false;
		}
		for (;;) {
			if (glob_match(pattern, text)) {
				return true;
			}
			if (*text == '\0') {
				return false;
			}
			text++;
		}
	}
	if (*pattern == '*') {
		for (;;) {
			if (glob_match(pattern + 1, text)) {
				return true;
			}
			if (*text == '\0' || *text == '/') {
				return false;
			}
			text++;
		}
	}
	if (*pattern == '?') {
		if (*text == '\0' || *text == '/') {
			return false;
		}
		return glob_match(pattern + 1, text + 1);
	}
	if (*pattern != *text) {
		return false;
	}
	return glob_match(pattern + 1, text + 1);
}

static bool find_skip_name(const char *name) {
	return strcmp(name, ".git") == 0 || strcmp(name, "node_modules") == 0;
}

typedef struct {
	const tau_coding_tools *tools;
	const char *pattern;
	tau_str *output;
	size_t count;
	size_t limit;
	bool limit_reached;
	bool byte_limit_reached;
} find_context;

static int find_walk(find_context *ctx, const char *dir_path, const char *prefix,
					 unsigned depth, tau_err *err) {
	tau_fs_dir_entry *entries = NULL;
	size_t count = 0;
	size_t i;
	int rc;

	rc = tau_fs_list_dir(dir_path, &entries, &count, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (count > 1) {
		qsort(entries, count, sizeof(*entries), dir_entry_compare);
	}
	for (i = 0; i < count; i++) {
		tau_str child_path;
		tau_str relative;
		const char *name = entries[i].name;
		bool matches;
		size_t needed;

		if (ctx->limit_reached || ctx->byte_limit_reached) {
			break;
		}
		if (entries[i].is_dir && find_skip_name(name)) {
			continue;
		}
		tau_str_init(&child_path);
		tau_str_init(&relative);
		rc = tau_path_join(&child_path, dir_path, name, err);
		if (rc != TAU_OK) {
			tau_str_free(&relative);
			tau_str_free(&child_path);
			break;
		}
		if (prefix != NULL && prefix[0] != '\0') {
			rc = tau_str_append_cstr(&relative, prefix, err);
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(&relative, "/", err);
			}
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(&relative, name, err);
		}
		if (rc != TAU_OK) {
			tau_str_free(&relative);
			tau_str_free(&child_path);
			break;
		}
		if (entries[i].is_dir && !entries[i].is_symlink) {
			if (depth < 32) {
				rc = find_walk(ctx, child_path.data, relative.data, depth + 1, err);
			}
			tau_str_free(&relative);
			tau_str_free(&child_path);
			if (rc != TAU_OK) {
				break;
			}
			continue;
		}
		matches = glob_match(ctx->pattern, relative.data);
		if (!matches && strchr(ctx->pattern, '/') == NULL) {
			matches = glob_match(ctx->pattern, name);
		}
		if (matches) {
			needed = relative.len + (ctx->output->len != 0 ? 1 : 0);
			if (ctx->tools->max_read_bytes != 0 &&
				ctx->output->len + needed > ctx->tools->max_read_bytes) {
				ctx->byte_limit_reached = true;
				tau_str_free(&relative);
				tau_str_free(&child_path);
				break;
			}
			if (ctx->output->len != 0) {
				rc = tau_str_append_cstr(ctx->output, "\n", err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append(ctx->output, relative.data, relative.len, err);
			}
			if (rc != TAU_OK) {
				tau_str_free(&relative);
				tau_str_free(&child_path);
				break;
			}
			ctx->count++;
			if (ctx->count >= ctx->limit) {
				ctx->limit_reached = true;
				tau_str_free(&relative);
				tau_str_free(&child_path);
				break;
			}
		}
		tau_str_free(&relative);
		tau_str_free(&child_path);
	}
	tau_fs_dir_entries_free(entries, count);
	return rc;
}

static int ls_execute(tau_agent *agent, const tau_agent_tool_call *call,
					  tau_agent_tool_result *result, void *userdata, tau_err *err) {
	const tau_coding_tools *tools = (const tau_coding_tools *)userdata;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	yyjson_val *path_value;
	yyjson_val *limit_value;
	const char *path = ".";
	tau_str resolved;
	tau_str output;
	tau_fs_dir_entry *entries = NULL;
	size_t count = 0;
	size_t limit = 500;
	size_t i;
	bool entry_limit_reached = false;
	bool byte_limit_reached = false;
	int rc;

	(void)agent;
	tau_str_init(&resolved);
	tau_str_init(&output);
	if (call->arguments_json != NULL) {
		doc = yyjson_read(call->arguments_json, strlen(call->arguments_json), YYJSON_READ_NOFLAG);
		if (doc == NULL) {
			return result_error(result, "invalid ls arguments", err);
		}
		root = yyjson_doc_get_root(doc);
		if (root != NULL && yyjson_is_obj(root)) {
			path_value = yyjson_obj_get(root, "path");
			if (path_value != NULL && yyjson_is_str(path_value)) {
				path = yyjson_get_str(path_value);
			}
			limit_value = yyjson_obj_get(root, "limit");
			if (limit_value != NULL && yyjson_is_int(limit_value)) {
				int64_t requested = yyjson_get_sint(limit_value);

				if (requested > 0) {
					limit = (size_t)requested;
				}
			}
		}
	}
	rc = resolve_path(tools, path, &resolved, err);
	if (rc != TAU_OK) {
		goto done;
	}
	if (!tau_fs_exists(resolved.data)) {
		rc = tool_errorf(result, err, "Path not found: %s", resolved.data);
		goto done;
	}
	if (!tau_fs_is_dir(resolved.data)) {
		rc = tool_errorf(result, err, "Not a directory: %s", resolved.data);
		goto done;
	}
	rc = tau_fs_list_dir(resolved.data, &entries, &count, err);
	if (rc != TAU_OK) {
		rc = tool_errorf(result, err, "Cannot read directory: %s", resolved.data);
		goto done;
	}
	if (count > 1) {
		qsort(entries, count, sizeof(*entries), dir_entry_compare);
	}
	for (i = 0; i < count; i++) {
		size_t name_len = strlen(entries[i].name);
		size_t needed = name_len + (entries[i].is_dir ? 1 : 0) + (output.len != 0 ? 1 : 0);

		if (i >= limit) {
			entry_limit_reached = true;
			break;
		}
		if (tools->max_read_bytes != 0 && output.len + needed > tools->max_read_bytes) {
			byte_limit_reached = true;
			break;
		}
		if (output.len != 0) {
			rc = tau_str_append_cstr(&output, "\n", err);
			if (rc != TAU_OK) {
				goto done;
			}
		}
		rc = tau_str_append_cstr(&output, entries[i].name, err);
		if (rc == TAU_OK && entries[i].is_dir) {
			rc = tau_str_append_cstr(&output, "/", err);
		}
		if (rc != TAU_OK) {
			goto done;
		}
	}
	if (output.len == 0 && !entry_limit_reached && !byte_limit_reached) {
		rc = tau_str_append_cstr(&output, "(empty directory)", err);
	}
	if (rc == TAU_OK && (entry_limit_reached || byte_limit_reached)) {
		char note[160];

		if (entry_limit_reached) {
			(void)snprintf(note, sizeof(note),
						   "\n\n[%zu entries limit reached. Use limit=%zu for more]",
						   limit, limit > SIZE_MAX / 2 ? limit : limit * 2);
		} else {
			char size_text[32];

			format_size(tools->max_read_bytes, size_text, sizeof(size_text));
			(void)snprintf(note, sizeof(note), "\n\n[%s limit reached]", size_text);
		}
		rc = tau_str_append_cstr(&output, note, err);
	}
	if (rc == TAU_OK) {
		rc = tau_agent_tool_result_set_text(result, output.data, output.len, err);
	}
done:
	tau_fs_dir_entries_free(entries, count);
	tau_str_free(&output);
	tau_str_free(&resolved);
	yyjson_doc_free(doc);
	return rc;
}

static int find_execute(tau_agent *agent, const tau_agent_tool_call *call,
						tau_agent_tool_result *result, void *userdata, tau_err *err) {
	const tau_coding_tools *tools = (const tau_coding_tools *)userdata;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	yyjson_val *path_value;
	yyjson_val *limit_value;
	const char *path = ".";
	const char *pattern;
	tau_str resolved;
	tau_str output;
	find_context ctx;
	size_t limit = 1000;
	int rc;

	(void)agent;
	tau_str_init(&resolved);
	tau_str_init(&output);
	if (call->arguments_json == NULL) {
		return result_error(result, "find requires arguments", err);
	}
	doc = yyjson_read(call->arguments_json, strlen(call->arguments_json), YYJSON_READ_NOFLAG);
	if (doc == NULL) {
		return result_error(result, "invalid find arguments", err);
	}
	root = yyjson_doc_get_root(doc);
	if (root == NULL || !yyjson_is_obj(root)) {
		yyjson_doc_free(doc);
		return result_error(result, "find arguments must be an object", err);
	}
	if (parse_string(root, "pattern", &pattern, NULL) != TAU_OK) {
		yyjson_doc_free(doc);
		return result_error(result, "find requires a pattern", err);
	}
	path_value = yyjson_obj_get(root, "path");
	if (path_value != NULL && yyjson_is_str(path_value)) {
		path = yyjson_get_str(path_value);
	}
	limit_value = yyjson_obj_get(root, "limit");
	if (limit_value != NULL && yyjson_is_int(limit_value)) {
		int64_t requested = yyjson_get_sint(limit_value);

		if (requested > 0) {
			limit = (size_t)requested;
		}
	}
	rc = resolve_path(tools, path, &resolved, err);
	if (rc != TAU_OK) {
		goto done;
	}
	if (!tau_fs_exists(resolved.data)) {
		rc = tool_errorf(result, err, "Path not found: %s", resolved.data);
		goto done;
	}
	memset(&ctx, 0, sizeof(ctx));
	ctx.tools = tools;
	ctx.pattern = pattern;
	ctx.output = &output;
	ctx.limit = limit;
	if (tau_fs_is_dir(resolved.data)) {
		rc = find_walk(&ctx, resolved.data, "", 0, err);
	} else {
		tau_str base;

		tau_str_init(&base);
		rc = tau_path_basename(resolved.data, &base, err);
		if (rc == TAU_OK && glob_match(pattern, base.data)) {
			rc = tau_str_append(&output, base.data, base.len, err);
			ctx.count = 1;
		}
		tau_str_free(&base);
	}
	if (rc != TAU_OK) {
		goto done;
	}
	if (ctx.count == 0) {
		rc = tau_agent_tool_result_set_text(result, "No files found matching pattern",
											sizeof("No files found matching pattern") - 1, err);
		goto done;
	}
	if (ctx.limit_reached || ctx.byte_limit_reached) {
		char note[160];

		if (ctx.limit_reached) {
			(void)snprintf(note, sizeof(note), "\n\n[%zu results limit reached]", limit);
		} else {
			char size_text[32];

			format_size(tools->max_read_bytes, size_text, sizeof(size_text));
			(void)snprintf(note, sizeof(note), "\n\n[%s limit reached]", size_text);
		}
		rc = tau_str_append_cstr(&output, note, err);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	rc = tau_agent_tool_result_set_text(result, output.data, output.len, err);
done:
	tau_str_free(&output);
	tau_str_free(&resolved);
	yyjson_doc_free(doc);
	return rc;
}

typedef struct {
	const tau_coding_tools *tools;
	regex_t regex;
	bool has_regex;
	const char *glob;
	size_t limit;
	size_t context;
	size_t count;
	bool limit_reached;
	bool byte_limit_reached;
	bool lines_truncated;
	tau_str *output;
} grep_context;

static int grep_compile(const char *pattern, bool literal, bool ignore_case, regex_t *regex,
						tau_err *err) {
	tau_str escaped;
	const char *compiled = pattern;
	int flags = REG_EXTENDED | REG_NOSUB;
	int rc;
	size_t i;

	if (ignore_case) {
		flags |= REG_ICASE;
	}
	if (literal) {
		tau_str_init(&escaped);
		for (i = 0; pattern[i] != '\0'; i++) {
			if (strchr(".[](){}*+?|^$\\", pattern[i]) != NULL) {
				rc = tau_str_append_cstr(&escaped, "\\", err);
				if (rc != TAU_OK) {
					tau_str_free(&escaped);
					return rc;
				}
			}
			rc = tau_str_append(&escaped, pattern + i, 1, err);
			if (rc != TAU_OK) {
				tau_str_free(&escaped);
				return rc;
			}
		}
		compiled = escaped.data != NULL ? escaped.data : "";
	}
	rc = regcomp(regex, compiled, flags);
	if (literal) {
		tau_str_free(&escaped);
	}
	if (rc != 0) {
		char message[256];
		size_t n = regerror(rc, regex, message, sizeof(message));

		if (n == 0) {
			(void)snprintf(message, sizeof(message), "invalid regular expression");
		}
		tau_err_set(err, TAU_ERR_PARSE, "grep", "invalid pattern: %s", message);
		return TAU_ERR_PARSE;
	}
	return TAU_OK;
}

static int grep_append_line(grep_context *ctx, const char *display, size_t line_index,
							const unsigned char *data, size_t start, size_t end,
							bool is_match, tau_err *err) {
	tau_str line;
	char number[32];
	size_t text_len;
	size_t needed;
	bool truncated = false;
	int rc;

	while (end > start && data[end - 1] == '\r') {
		end--;
	}
	text_len = end - start;
	if (text_len > GREP_MAX_LINE_LENGTH) {
		text_len = GREP_MAX_LINE_LENGTH;
		truncated = true;
		ctx->lines_truncated = true;
	}
	tau_str_init(&line);
	rc = tau_str_append_cstr(&line, display, err);
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&line, is_match ? ":" : "-", err);
	}
	if (rc == TAU_OK) {
		(void)snprintf(number, sizeof(number), "%zu", line_index + 1);
		rc = tau_str_append_cstr(&line, number, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&line, is_match ? ": " : "- ", err);
	}
	if (rc == TAU_OK && text_len != 0) {
		rc = tau_str_append(&line, (const char *)data + start, text_len, err);
	}
	if (rc == TAU_OK && truncated) {
		rc = tau_str_append_cstr(&line, "... [truncated]", err);
	}
	if (rc != TAU_OK) {
		tau_str_free(&line);
		return rc;
	}
	needed = line.len + (ctx->output->len != 0 ? 1 : 0);
	if (ctx->tools->max_read_bytes != 0 &&
		ctx->output->len + needed > ctx->tools->max_read_bytes) {
		ctx->byte_limit_reached = true;
		tau_str_free(&line);
		return TAU_OK;
	}
	if (ctx->output->len != 0) {
		rc = tau_str_append_cstr(ctx->output, "\n", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append(ctx->output, line.data, line.len, err);
	}
	tau_str_free(&line);
	return rc;
}

static int grep_file(grep_context *ctx, const char *path, const char *display, tau_err *err) {
	tau_buf data;
	size_t total_lines;
	size_t line_index;
	int rc;

	tau_buf_init(&data);
	rc = tau_fs_read_file(path, &data, err);
	if (rc != TAU_OK) {
		tau_buf_free(&data);
		return TAU_OK;
	}
	if (data.len != 0 && memchr(data.data, '\0', data.len) != NULL) {
		tau_buf_free(&data);
		return TAU_OK;
	}
	total_lines = count_lines(data.data, data.len);
	for (line_index = 0; line_index < total_lines; line_index++) {
		size_t start;
		size_t end;
		size_t text_len;
		char *text;
		int match;

		if (ctx->limit_reached || ctx->byte_limit_reached) {
			break;
		}
		if (!line_bounds(data.data, data.len, line_index, &start, &end)) {
			break;
		}
		while (end > start && data.data[end - 1] == '\r') {
			end--;
		}
		text_len = end - start;
		text = (char *)malloc(text_len + 1);
		if (text == NULL) {
			tau_buf_free(&data);
			return TAU_ERR_NOMEM;
		}
		if (text_len != 0) {
			memcpy(text, data.data + start, text_len);
		}
		text[text_len] = '\0';
		match = regexec(&ctx->regex, text, 0, NULL, 0) == 0;
		free(text);
		if (!match) {
			continue;
		}
		{
			size_t first = ctx->context > line_index ? 0 : line_index - ctx->context;
			size_t last;
			size_t current;

			if (ctx->context >= total_lines - line_index) {
				last = total_lines - 1;
			} else {
				last = line_index + ctx->context;
			}
			for (current = first; current <= last; current++) {
				size_t current_start;
				size_t current_end;

				if (ctx->byte_limit_reached) {
					break;
				}
				if (!line_bounds(data.data, data.len, current, &current_start, &current_end)) {
					break;
				}
				rc = grep_append_line(ctx, display, current, data.data, current_start,
									  current_end, current == line_index, err);
				if (rc != TAU_OK) {
					tau_buf_free(&data);
					return rc;
				}
			}
		}
		if (ctx->byte_limit_reached) {
			break;
		}
		ctx->count++;
		if (ctx->count >= ctx->limit) {
			ctx->limit_reached = true;
			break;
		}
	}
	tau_buf_free(&data);
	return TAU_OK;
}

static bool grep_glob_matches(const char *glob, const char *relative, const char *name) {
	if (glob == NULL) {
		return true;
	}
	if (glob_match(glob, relative)) {
		return true;
	}
	return strchr(glob, '/') == NULL && glob_match(glob, name);
}

static int grep_walk(grep_context *ctx, const char *dir_path, const char *prefix,
					 unsigned depth, tau_err *err) {
	tau_fs_dir_entry *entries = NULL;
	size_t count = 0;
	size_t i;
	int rc;

	rc = tau_fs_list_dir(dir_path, &entries, &count, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (count > 1) {
		qsort(entries, count, sizeof(*entries), dir_entry_compare);
	}
	for (i = 0; i < count; i++) {
		tau_str child_path;
		tau_str relative;
		const char *name = entries[i].name;

		if (ctx->limit_reached || ctx->byte_limit_reached) {
			break;
		}
		if (entries[i].is_dir && find_skip_name(name)) {
			continue;
		}
		tau_str_init(&child_path);
		tau_str_init(&relative);
		rc = tau_path_join(&child_path, dir_path, name, err);
		if (rc != TAU_OK) {
			tau_str_free(&relative);
			tau_str_free(&child_path);
			break;
		}
		if (prefix != NULL && prefix[0] != '\0') {
			rc = tau_str_append_cstr(&relative, prefix, err);
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(&relative, "/", err);
			}
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(&relative, name, err);
		}
		if (rc != TAU_OK) {
			tau_str_free(&relative);
			tau_str_free(&child_path);
			break;
		}
		if (entries[i].is_dir && !entries[i].is_symlink) {
			if (depth < 32) {
				rc = grep_walk(ctx, child_path.data, relative.data, depth + 1, err);
			}
			tau_str_free(&relative);
			tau_str_free(&child_path);
			if (rc != TAU_OK) {
				break;
			}
			continue;
		}
		if (grep_glob_matches(ctx->glob, relative.data, name)) {
			rc = grep_file(ctx, child_path.data, relative.data, err);
			if (rc != TAU_OK) {
				tau_str_free(&relative);
				tau_str_free(&child_path);
				break;
			}
		}
		tau_str_free(&relative);
		tau_str_free(&child_path);
	}
	tau_fs_dir_entries_free(entries, count);
	return rc;
}

static int grep_execute(tau_agent *agent, const tau_agent_tool_call *call,
						tau_agent_tool_result *result, void *userdata, tau_err *err) {
	const tau_coding_tools *tools = (const tau_coding_tools *)userdata;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	yyjson_val *value;
	const char *pattern;
	const char *path = ".";
	const char *glob = NULL;
	bool ignore_case = false;
	bool literal = false;
	size_t context = 0;
	size_t limit = 100;
	tau_str resolved;
	tau_str output;
	grep_context ctx;
	bool compiled = false;
	int rc;

	(void)agent;
	tau_str_init(&resolved);
	tau_str_init(&output);
	if (call->arguments_json == NULL) {
		return result_error(result, "grep requires arguments", err);
	}
	doc = yyjson_read(call->arguments_json, strlen(call->arguments_json), YYJSON_READ_NOFLAG);
	if (doc == NULL) {
		return result_error(result, "invalid grep arguments", err);
	}
	root = yyjson_doc_get_root(doc);
	if (root == NULL || !yyjson_is_obj(root)) {
		yyjson_doc_free(doc);
		return result_error(result, "grep arguments must be an object", err);
	}
	if (parse_string(root, "pattern", &pattern, NULL) != TAU_OK) {
		yyjson_doc_free(doc);
		return result_error(result, "grep requires a pattern", err);
	}
	value = yyjson_obj_get(root, "path");
	if (value != NULL && yyjson_is_str(value)) {
		path = yyjson_get_str(value);
	}
	value = yyjson_obj_get(root, "glob");
	if (value != NULL && yyjson_is_str(value)) {
		glob = yyjson_get_str(value);
	}
	value = yyjson_obj_get(root, "ignoreCase");
	if (value != NULL && yyjson_is_bool(value)) {
		ignore_case = yyjson_get_bool(value);
	}
	value = yyjson_obj_get(root, "literal");
	if (value != NULL && yyjson_is_bool(value)) {
		literal = yyjson_get_bool(value);
	}
	value = yyjson_obj_get(root, "context");
	if (value != NULL && yyjson_is_int(value)) {
		int64_t requested = yyjson_get_sint(value);

		if (requested > 0) {
			context = (size_t)requested;
		}
	}
	value = yyjson_obj_get(root, "limit");
	if (value != NULL && yyjson_is_int(value)) {
		int64_t requested = yyjson_get_sint(value);

		if (requested > 0) {
			limit = (size_t)requested;
		}
	}
	rc = resolve_path(tools, path, &resolved, err);
	if (rc != TAU_OK) {
		goto done;
	}
	if (!tau_fs_exists(resolved.data)) {
		rc = tool_errorf(result, err, "Path not found: %s", resolved.data);
		goto done;
	}
	memset(&ctx, 0, sizeof(ctx));
	rc = grep_compile(pattern, literal, ignore_case, &ctx.regex, err);
	if (rc != TAU_OK) {
		rc = tool_errorf(result, err, "Invalid pattern: %s", err->message);
		goto done;
	}
	compiled = true;
	ctx.tools = tools;
	ctx.glob = glob;
	ctx.limit = limit;
	ctx.context = context;
	ctx.output = &output;
	if (tau_fs_is_dir(resolved.data)) {
		rc = grep_walk(&ctx, resolved.data, "", 0, err);
	} else {
		tau_str base;

		tau_str_init(&base);
		rc = tau_path_basename(resolved.data, &base, err);
		if (rc == TAU_OK && grep_glob_matches(glob, base.data, base.data)) {
			rc = grep_file(&ctx, resolved.data, base.data, err);
		}
		tau_str_free(&base);
	}
	if (rc != TAU_OK) {
		goto done;
	}
	if (output.len == 0 && !ctx.byte_limit_reached) {
		rc = tau_agent_tool_result_set_text(result, "No matches found",
											sizeof("No matches found") - 1, err);
		goto done;
	}
	if (ctx.limit_reached || ctx.byte_limit_reached || ctx.lines_truncated) {
		tau_str notice;

		tau_str_init(&notice);
		if (ctx.limit_reached) {
			char part[160];

			(void)snprintf(part, sizeof(part),
						   "%zu matches limit reached. Use limit=%zu for more, or refine pattern",
						   limit, limit > SIZE_MAX / 2 ? limit : limit * 2);
			rc = tau_str_append_cstr(&notice, part, err);
		}
		if (rc == TAU_OK && ctx.byte_limit_reached) {
			char size_text[32];
			char part[64];

			format_size(tools->max_read_bytes, size_text, sizeof(size_text));
			(void)snprintf(part, sizeof(part), "%s limit reached", size_text);
			if (notice.len != 0) {
				rc = tau_str_append_cstr(&notice, ". ", err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(&notice, part, err);
			}
		}
		if (rc == TAU_OK && ctx.lines_truncated) {
			char part[128];

			(void)snprintf(part, sizeof(part),
						   "Some lines truncated to %d chars. Use read tool to see full lines",
						   GREP_MAX_LINE_LENGTH);
			if (notice.len != 0) {
				rc = tau_str_append_cstr(&notice, ". ", err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(&notice, part, err);
			}
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(&output, "\n\n[", err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append(&output, notice.data, notice.len, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(&output, "]", err);
		}
		tau_str_free(&notice);
	}
	if (rc == TAU_OK) {
		rc = tau_agent_tool_result_set_text(result, output.data, output.len, err);
	}
done:
	if (compiled) {
		regfree(&ctx.regex);
	}
	tau_str_free(&output);
	tau_str_free(&resolved);
	yyjson_doc_free(doc);
	return rc;
}

static size_t bash_tail_start(const tau_buf *output, size_t max_lines, size_t max_bytes) {
	size_t start = 0;
	size_t total_lines;
	size_t skip;
	size_t seen = 0;
	size_t i;

	if (max_bytes != 0 && output->len > max_bytes) {
		start = output->len - max_bytes;
	}
	if (max_lines == 0) {
		return start;
	}
	total_lines = count_lines(output->data, output->len);
	if (total_lines <= max_lines) {
		return start;
	}
	skip = total_lines - max_lines;
	for (i = 0; i < output->len; i++) {
		if (output->data[i] == '\n') {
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

static int bash_execute(tau_agent *agent, const tau_agent_tool_call *call,
						tau_agent_tool_result *result, void *userdata, tau_err *err) {
	const tau_coding_tools *tools = (const tau_coding_tools *)userdata;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	yyjson_val *timeout_value;
	const char *command;
	const char *cwd;
	unsigned timeout_ms = 0;
	unsigned timeout_seconds = 0;
	tau_buf output;
	tau_str text;
	size_t start;
	bool truncated;
	int exit_code = -1;
	bool timed_out = false;
	int rc;

	(void)agent;
	tau_buf_init(&output);
	tau_str_init(&text);
	if (call->arguments_json == NULL) {
		return result_error(result, "bash requires arguments", err);
	}
	doc = yyjson_read(call->arguments_json, strlen(call->arguments_json), YYJSON_READ_NOFLAG);
	if (doc == NULL) {
		return result_error(result, "invalid bash arguments", err);
	}
	root = yyjson_doc_get_root(doc);
	if (root == NULL || !yyjson_is_obj(root)) {
		yyjson_doc_free(doc);
		return result_error(result, "bash arguments must be an object", err);
	}
	if (parse_string(root, "command", &command, NULL) != TAU_OK) {
		yyjson_doc_free(doc);
		return result_error(result, "bash requires a command", err);
	}
	timeout_value = yyjson_obj_get(root, "timeout");
	if (timeout_value != NULL && yyjson_is_int(timeout_value)) {
		int64_t requested = yyjson_get_sint(timeout_value);

		if (requested <= 0) {
			rc = tool_errorf(result, err, "Invalid timeout: must be a positive number of seconds");
			goto done;
		}
		if (requested > 2147483) {
			rc = tool_errorf(result, err, "Invalid timeout: maximum is 2147483 seconds");
			goto done;
		}
		timeout_seconds = (unsigned)requested;
		timeout_ms = timeout_seconds * 1000u;
	}
	cwd = tools->cwd.data != NULL ? tools->cwd.data : ".";
	if (!tau_fs_is_dir(cwd)) {
		rc = tool_errorf(result, err, "Working directory does not exist: %s", cwd);
		goto done;
	}
	rc = tau_proc_run(command, cwd, timeout_ms, &output, &exit_code, err);
	timed_out = rc == TAU_ERR_TIMEOUT;
	if (rc != TAU_OK && !timed_out) {
		rc = tool_errorf(result, err, "Failed to run command: %s", err->message);
		goto done;
	}
	start = bash_tail_start(&output, tools->max_read_lines, tools->max_read_bytes);
	truncated = start != 0;
	if (start < output.len) {
		rc = tau_str_append(&text, (const char *)output.data + start, output.len - start, err);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	if (text.len == 0) {
		rc = tau_str_append_cstr(&text, "(no output)", err);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	if (truncated) {
		char size_text[32];
		char notice[160];

		format_size(tools->max_read_bytes, size_text, sizeof(size_text));
		(void)snprintf(notice, sizeof(notice),
					   "\n\n[Output truncated to last %zu lines or %s]",
					   tools->max_read_lines, size_text);
		rc = tau_str_append_cstr(&text, notice, err);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	if (timed_out) {
		char status[128];

		(void)snprintf(status, sizeof(status), "\n\nCommand timed out after %u seconds",
					   timeout_seconds);
		rc = tau_str_append_cstr(&text, status, err);
		if (rc == TAU_OK) {
			rc = tau_agent_tool_result_set_error(result, text.data, text.len, err);
		}
		goto done;
	}
	if (exit_code != 0) {
		char status[128];

		(void)snprintf(status, sizeof(status), "\n\nCommand exited with code %d", exit_code);
		rc = tau_str_append_cstr(&text, status, err);
		if (rc == TAU_OK) {
			rc = tau_agent_tool_result_set_error(result, text.data, text.len, err);
		}
		goto done;
	}
	rc = tau_agent_tool_result_set_text(result, text.data, text.len, err);
done:
	tau_str_free(&text);
	tau_buf_free(&output);
	yyjson_doc_free(doc);
	return rc;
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

static bool detect_crlf(const unsigned char *data, size_t len) {
	size_t i;

	for (i = 0; i < len; i++) {
		if (data[i] == '\n') {
			return i != 0 && data[i - 1] == '\r';
		}
	}
	return false;
}

static int edit_execute(tau_agent *agent, const tau_agent_tool_call *call,
						tau_agent_tool_result *result, void *userdata, tau_err *err) {
	const tau_coding_tools *tools = (const tau_coding_tools *)userdata;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	yyjson_val *edits_value;
	const char *path = NULL;
	const unsigned char *file_data;
	size_t file_len;
	size_t edit_count = 0;
	edit_item *items = NULL;
	tau_buf raw;
	tau_str content;
	tau_str resolved;
	tau_str result_content;
	tau_buf final;
	bool has_bom = false;
	bool crlf = false;
	size_t i;
	size_t last = 0;
	int rc;

	(void)agent;
	tau_buf_init(&raw);
	tau_str_init(&content);
	tau_str_init(&resolved);
	tau_str_init(&result_content);
	tau_buf_init(&final);
	if (call->arguments_json == NULL) {
		return result_error(result, "edit requires arguments", err);
	}
	doc = yyjson_read(call->arguments_json, strlen(call->arguments_json), YYJSON_READ_NOFLAG);
	if (doc == NULL) {
		return result_error(result, "invalid edit arguments", err);
	}
	root = yyjson_doc_get_root(doc);
	if (root == NULL || !yyjson_is_obj(root)) {
		yyjson_doc_free(doc);
		return result_error(result, "edit arguments must be an object", err);
	}
	rc = parse_string(root, "path", &path, NULL);
	if (rc != TAU_OK) {
		rc = result_error(result, "edit requires a path", err);
		goto done;
	}
	edits_value = yyjson_obj_get(root, "edits");
	if (edits_value == NULL || !yyjson_is_arr(edits_value) ||
		yyjson_arr_size(edits_value) == 0) {
		rc = tool_errorf(result, err, "edits must contain at least one replacement.");
		goto done;
	}
	edit_count = yyjson_arr_size(edits_value);
	items = (edit_item *)calloc(edit_count, sizeof(*items));
	if (items == NULL) {
		rc = TAU_ERR_NOMEM;
		goto done;
	}
	for (i = 0; i < edit_count; i++) {
		tau_str_init(&items[i].old_text);
		tau_str_init(&items[i].new_text);
	}
	for (i = 0; i < edit_count; i++) {
		yyjson_val *edit = yyjson_arr_get(edits_value, i);
		const char *old_text;
		const char *new_text;
		size_t old_len;
		size_t new_len;

		if (edit == NULL || !yyjson_is_obj(edit)) {
			rc = tool_errorf(result, err, "edits[%zu] must be an object.", i);
			goto done;
		}
		if (parse_string(edit, "oldText", &old_text, &old_len) != TAU_OK ||
			parse_string(edit, "newText", &new_text, &new_len) != TAU_OK) {
			rc = tool_errorf(result, err, "edits[%zu] requires oldText and newText.", i);
			goto done;
		}
		if (old_len == 0) {
			if (edit_count == 1) {
				rc = tool_errorf(result, err, "oldText must not be empty in %s.", path);
			} else {
				rc = tool_errorf(result, err, "edits[%zu].oldText must not be empty in %s.", i,
								path);
			}
			goto done;
		}
		rc = normalize_newlines(old_text, old_len, &items[i].old_text, err);
		if (rc == TAU_OK) {
			rc = normalize_newlines(new_text, new_len, &items[i].new_text, err);
		}
		if (rc != TAU_OK) {
			goto done;
		}
	}
	rc = resolve_path(tools, path, &resolved, err);
	if (rc != TAU_OK) {
		goto done;
	}
	rc = tau_fs_read_file(resolved.data, &raw, err);
	if (rc != TAU_OK) {
		rc = tool_errorf(result, err, "Could not edit file: %s.", path);
		goto done;
	}
	file_data = raw.data;
	file_len = raw.len;
	if (file_len >= 3 && file_data[0] == 0xEF && file_data[1] == 0xBB && file_data[2] == 0xBF) {
		has_bom = true;
		file_data += 3;
		file_len -= 3;
	}
	if (file_len != 0 && memchr(file_data, '\0', file_len) != NULL) {
		rc = tool_errorf(result, err, "binary files are not supported by edit");
		goto done;
	}
	crlf = detect_crlf(file_data, file_len);
	rc = normalize_newlines((const char *)file_data, file_len, &content, err);
	if (rc != TAU_OK) {
		goto done;
	}
	for (i = 0; i < edit_count; i++) {
		const char *match;
		size_t occurrences;

		occurrences = count_occurrences(content.data, content.len, items[i].old_text.data,
										items[i].old_text.len);
		if (occurrences == 0) {
			if (edit_count == 1) {
				rc = tool_errorf(result, err,
								"Could not find the exact text in %s. The old text must match "
								"exactly including all whitespace and newlines.",
								path);
			} else {
				rc = tool_errorf(result, err,
								"Could not find edits[%zu] in %s. The oldText must match exactly "
								"including all whitespace and newlines.",
								i, path);
			}
			goto done;
		}
		if (occurrences > 1) {
			if (edit_count == 1) {
				rc = tool_errorf(result, err,
								"Found %zu occurrences of the text in %s. The text must be unique. "
								"Please provide more context to make it unique.",
								occurrences, path);
			} else {
				rc = tool_errorf(result, err,
								"Found %zu occurrences of edits[%zu] in %s. Each oldText must be "
								"unique. Please provide more context to make it unique.",
								occurrences, i, path);
			}
			goto done;
		}
		match = find_bytes(content.data, content.len, items[i].old_text.data,
						   items[i].old_text.len);
		items[i].match_index = (size_t)(match - content.data);
		items[i].match_len = items[i].old_text.len;
	}
	qsort(items, edit_count, sizeof(*items), edit_item_compare);
	for (i = 1; i < edit_count; i++) {
		if (items[i - 1].match_index + items[i - 1].match_len > items[i].match_index) {
			rc = tool_errorf(result, err,
							"edits[%zu] and edits[%zu] overlap in %s. Merge them into one edit or "
							"target disjoint regions.",
							i - 1, i, path);
			goto done;
		}
	}
	for (i = 0; i < edit_count; i++) {
		size_t chunk = items[i].match_index - last;

		if (chunk != 0) {
			rc = tau_str_append(&result_content, content.data + last, chunk, err);
			if (rc != TAU_OK) {
				goto done;
			}
		}
		if (items[i].new_text.len != 0) {
			rc = tau_str_append(&result_content, items[i].new_text.data,
								items[i].new_text.len, err);
			if (rc != TAU_OK) {
				goto done;
			}
		}
		last = items[i].match_index + items[i].match_len;
	}
	if (last < content.len) {
		rc = tau_str_append(&result_content, content.data + last, content.len - last, err);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	if (result_content.len == content.len &&
		(result_content.len == 0 ||
		 memcmp(result_content.data, content.data, result_content.len) == 0)) {
		if (edit_count == 1) {
			rc = tool_errorf(result, err,
							"No changes made to %s. The replacement produced identical content. "
							"This might indicate an issue with special characters or the text not "
							"existing as expected.",
							path);
		} else {
			rc = tool_errorf(result, err,
							"No changes made to %s. The replacements produced identical content.",
							path);
		}
		goto done;
	}
	if (has_bom) {
		static const unsigned char bom[] = {0xEF, 0xBB, 0xBF};

		rc = tau_buf_append(&final, bom, sizeof(bom), err);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	if (crlf) {
		for (i = 0; i < result_content.len; i++) {
			if (result_content.data[i] == '\n') {
				rc = tau_buf_append(&final, "\r\n", 2, err);
			} else {
				rc = tau_buf_append(&final, result_content.data + i, 1, err);
			}
			if (rc != TAU_OK) {
				goto done;
			}
		}
	} else if (result_content.len != 0) {
		rc = tau_buf_append(&final, result_content.data, result_content.len, err);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	rc = tau_fs_write_file(resolved.data, final.data, final.len, err);
	if (rc != TAU_OK) {
		rc = tool_errorf(result, err, "Could not write file: %s.", path);
		goto done;
	}
	{
		char success[512];

		(void)snprintf(success, sizeof(success), "Successfully replaced %zu block(s) in %s.",
					   edit_count, path);
		rc = tau_agent_tool_result_set_text(result, success, strlen(success), err);
	}
done:
	free_edit_items(items, edit_count);
	tau_buf_free(&final);
	tau_str_free(&result_content);
	tau_str_free(&resolved);
	tau_str_free(&content);
	tau_buf_free(&raw);
	yyjson_doc_free(doc);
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

static char *trim_token(char *text) {
	char *end;

	while (*text == ' ' || *text == '\t') {
		text++;
	}
	end = text + strlen(text);
	while (end > text && (end[-1] == ' ' || end[-1] == '\t')) {
		end--;
	}
	*end = '\0';
	return text;
}

static int split_csv(const char *csv, char ***out, size_t *out_len, tau_err *err) {
	char *copy;
	char *save = NULL;
	char *token;
	char **items = NULL;
	size_t len = 0;
	size_t cap = 0;
	int rc = TAU_OK;

	*out = NULL;
	*out_len = 0;
	if (csv == NULL) {
		return TAU_OK;
	}
	copy = strdup(csv);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "coding", "out of memory parsing tool list");
		return TAU_ERR_NOMEM;
	}
	token = strtok_r(copy, ",", &save);
	while (token != NULL) {
		char *name = trim_token(token);

		if (name[0] != '\0') {
			char **grown;
			char *item;

			if (len == cap) {
				size_t next = cap == 0 ? 8 : cap * 2;

				grown = (char **)realloc(items, next * sizeof(*grown));
				if (grown == NULL) {
					rc = TAU_ERR_NOMEM;
					goto done;
				}
				items = grown;
				cap = next;
			}
			item = strdup(name);
			if (item == NULL) {
				rc = TAU_ERR_NOMEM;
				goto done;
			}
			items[len++] = item;
		}
		token = strtok_r(NULL, ",", &save);
	}
	*out = items;
	*out_len = len;
	items = NULL;
	len = 0;

done:
	if (rc != TAU_OK) {
		tau_err_set(err, TAU_ERR_NOMEM, "coding", "out of memory parsing tool list");
	}
	while (len > 0) {
		free(items[--len]);
	}
	free(items);
	free(copy);
	return rc;
}

static void free_csv(char **items, size_t len) {
	size_t i;

	for (i = 0; i < len; i++) {
		free(items[i]);
	}
	free(items);
}

static bool tool_pattern_match(const char *pattern, const char *name) {
	size_t len;

	if (pattern == NULL || name == NULL) {
		return false;
	}
	if (strcmp(pattern, "*") == 0) {
		return true;
	}
	len = strlen(pattern);
	if (len != 0 && pattern[len - 1] == '*') {
		return strncmp(pattern, name, len - 1) == 0;
	}
	return strcmp(pattern, name) == 0;
}

int tau_coding_tools_select(tau_agent_tool *tools, size_t *count, const char *allow_csv,
							const char *deny_csv, bool no_tools, tau_err *err) {
	char **allow = NULL;
	char **deny = NULL;
	size_t allow_len = 0;
	size_t deny_len = 0;
	bool *selected = NULL;
	size_t i;
	size_t write = 0;
	bool allow_modifiers = false;
	bool allow_plain = false;
	int rc;

	if (tools == NULL || count == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "coding", "null tool list or count");
		return TAU_ERR_INVALID;
	}
	rc = split_csv(allow_csv, &allow, &allow_len, err);
	if (rc != TAU_OK) {
		return rc;
	}
	rc = split_csv(deny_csv, &deny, &deny_len, err);
	if (rc != TAU_OK) {
		goto done;
	}
	if (*count != 0) {
		selected = (bool *)malloc(*count * sizeof(*selected));
		if (selected == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "coding", "out of memory selecting tools");
			rc = TAU_ERR_NOMEM;
			goto done;
		}
	}
	for (i = 0; i < *count; i++) {
		selected[i] = true;
	}
	if (no_tools) {
		for (i = 0; i < *count; i++) {
			selected[i] = false;
		}
	} else if (allow != NULL) {
		for (i = 0; i < allow_len; i++) {
			if (allow[i][0] == '+' || allow[i][0] == '-') {
				allow_modifiers = true;
			} else {
				allow_plain = true;
			}
		}
		if (allow_modifiers && allow_plain) {
			tau_err_set(err, TAU_ERR_INVALID, "coding",
						"tool names cannot be mixed with +name or -name entries");
			rc = TAU_ERR_INVALID;
			goto done;
		}
		if (allow_modifiers) {
			size_t j;

			for (i = 0; i < allow_len; i++) {
				const char *name = allow[i] + 1;

				if (name[0] == '\0') {
					continue;
				}
				for (j = 0; j < *count; j++) {
					if (strcmp(tools[j].name, name) == 0) {
						selected[j] = allow[i][0] == '+';
					}
				}
			}
		} else {
			for (i = 0; i < *count; i++) {
				selected[i] = false;
			}
			for (i = 0; i < allow_len; i++) {
				size_t j;

				for (j = 0; j < *count; j++) {
					if (tool_pattern_match(allow[i], tools[j].name)) {
						selected[j] = true;
					}
				}
			}
		}
	}
	for (i = 0; i < deny_len; i++) {
		size_t j;

		for (j = 0; j < *count; j++) {
			if (tool_pattern_match(deny[i], tools[j].name)) {
				selected[j] = false;
			}
		}
	}
	for (i = 0; i < *count; i++) {
		if (selected[i]) {
			tools[write++] = tools[i];
		}
	}
	*count = write;
	rc = TAU_OK;

done:
	free(selected);
	free_csv(deny, deny_len);
	free_csv(allow, allow_len);
	return rc;
}

int tau_coding_tools_make(tau_coding_tools *tools, tau_agent_tool *out, size_t cap,
						  size_t *out_len, tau_err *err) {
	if (tools == NULL || out == NULL || out_len == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "coding", "null toolset or output");
		return TAU_ERR_INVALID;
	}
	if (cap < 7) {
		tau_err_set(err, TAU_ERR_INVALID, "coding",
					"need room for read, write, edit, ls, find, grep, and bash tools");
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
	out[2] = (tau_agent_tool){
		.name = "edit",
		.description = EDIT_DESCRIPTION,
		.parameters_json = EDIT_SCHEMA,
		.execution_mode = TAU_AGENT_TOOL_EXEC_INHERIT,
		.execute = edit_execute,
		.userdata = tools,
		.prepare_arguments = NULL,
	};
	out[3] = (tau_agent_tool){
		.name = "ls",
		.description = LS_DESCRIPTION,
		.parameters_json = LS_SCHEMA,
		.execution_mode = TAU_AGENT_TOOL_EXEC_INHERIT,
		.execute = ls_execute,
		.userdata = tools,
		.prepare_arguments = NULL,
	};
	out[4] = (tau_agent_tool){
		.name = "find",
		.description = FIND_DESCRIPTION,
		.parameters_json = FIND_SCHEMA,
		.execution_mode = TAU_AGENT_TOOL_EXEC_INHERIT,
		.execute = find_execute,
		.userdata = tools,
		.prepare_arguments = NULL,
	};
	out[5] = (tau_agent_tool){
		.name = "grep",
		.description = GREP_DESCRIPTION,
		.parameters_json = GREP_SCHEMA,
		.execution_mode = TAU_AGENT_TOOL_EXEC_INHERIT,
		.execute = grep_execute,
		.userdata = tools,
		.prepare_arguments = NULL,
	};
	out[6] = (tau_agent_tool){
		.name = "bash",
		.description = BASH_DESCRIPTION,
		.parameters_json = BASH_SCHEMA,
		.execution_mode = TAU_AGENT_TOOL_EXEC_INHERIT,
		.execute = bash_execute,
		.userdata = tools,
		.prepare_arguments = NULL,
	};
	*out_len = 7;
	return TAU_OK;
}
