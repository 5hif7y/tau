#include "coding/prompts.h"

#include "core/buf.h"
#include "platform/fs.h"
#include "platform/path.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	char **items;
	size_t len;
	size_t cap;
} arg_list;

static char *dup_span(const char *data, size_t len, tau_err *err) {
	char *copy;

	if (data == NULL && len != 0) {
		tau_err_set(err, TAU_ERR_INVALID, "prompts", "null string");
		return NULL;
	}
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "prompts", "out of memory copying string");
		return NULL;
	}
	if (len != 0) {
		memcpy(copy, data, len);
	}
	copy[len] = '\0';
	return copy;
}

static void trim_span(const char *data, size_t len, const char **out, size_t *out_len) {
	size_t start = 0;
	size_t end = len;

	while (start < end && isspace((unsigned char)data[start])) {
		start++;
	}
	while (end > start && isspace((unsigned char)data[end - 1])) {
		end--;
	}
	*out = data + start;
	*out_len = end - start;
}

static bool ends_with(const char *text, const char *suffix) {
	size_t text_len = strlen(text);
	size_t suffix_len = strlen(suffix);

	return text_len >= suffix_len && strcmp(text + text_len - suffix_len, suffix) == 0;
}

static int normalize_text(const char *data, size_t len, tau_str *out, tau_err *err) {
	size_t i = 0;
	int rc = TAU_OK;

	tau_str_clear(out);
	if (len >= 3 && (unsigned char)data[0] == 0xEF && (unsigned char)data[1] == 0xBB &&
		(unsigned char)data[2] == 0xBF) {
		i = 3;
	}
	for (; i < len && rc == TAU_OK; i++) {
		if (data[i] == '\r') {
			if (i + 1 < len && data[i + 1] == '\n') {
				i++;
			}
			rc = tau_str_append(out, "\n", 1, err);
		} else {
			rc = tau_str_append(out, &data[i], 1, err);
		}
	}
	return rc;
}

static char *dup_unquoted(const char *data, size_t len, tau_err *err) {
	if (len >= 2 && ((data[0] == '"' && data[len - 1] == '"') ||
					 (data[0] == '\'' && data[len - 1] == '\''))) {
		data++;
		len -= 2;
	}
	return dup_span(data, len, err);
}

static int parse_frontmatter(const char *text, char **description, char **argument_hint,
							 tau_str *body, tau_err *err) {
	const char *body_start = text;
	const char *yaml = NULL;
	size_t yaml_len = 0;

	*description = NULL;
	*argument_hint = NULL;
	tau_str_clear(body);
	if (strncmp(text, "---", 3) == 0 && text[3] == '\n') {
		const char *end = strstr(text + 3, "\n---");

		if (end != NULL) {
			const char *yaml_start = text + 4;

			yaml = yaml_start;
			yaml_len = end > yaml_start ? (size_t)(end - yaml_start) : 0;
			body_start = end + 4;
		}
	}
	if (yaml != NULL) {
		const char *line = yaml;
		const char *yaml_end = yaml + yaml_len;

		while (line < yaml_end) {
			const char *line_end = (const char *)memchr(line, '\n', (size_t)(yaml_end - line));
			const char *trimmed;
			size_t trimmed_len;

			if (line_end == NULL) {
				line_end = yaml_end;
			}
			trim_span(line, (size_t)(line_end - line), &trimmed, &trimmed_len);
			if (trimmed_len != 0 && trimmed[0] != '#') {
				const char *colon = (const char *)memchr(trimmed, ':', trimmed_len);

				if (colon != NULL) {
					const char *key;
					const char *value;
					size_t key_len;
					size_t value_len;

					trim_span(trimmed, (size_t)(colon - trimmed), &key, &key_len);
					trim_span(colon + 1, trimmed_len - (size_t)(colon + 1 - trimmed),
							  &value, &value_len);
					if (key_len == 11 && strncmp(key, "description", 11) == 0) {
						free(*description);
						*description = dup_unquoted(value, value_len, err);
						if (*description == NULL) {
							return err != NULL ? err->code : TAU_ERR_NOMEM;
						}
					} else if (key_len == 13 && strncmp(key, "argument-hint", 13) == 0) {
						free(*argument_hint);
						*argument_hint = dup_unquoted(value, value_len, err);
						if (*argument_hint == NULL) {
							return err != NULL ? err->code : TAU_ERR_NOMEM;
						}
					}
				}
			}
			line = line_end < yaml_end ? line_end + 1 : yaml_end;
		}
	}
	{
		const char *trimmed;
		size_t trimmed_len;

		trim_span(body_start, strlen(body_start), &trimmed, &trimmed_len);
		return tau_str_set(body, trimmed, trimmed_len, err);
	}
}

static char *fallback_description(const char *body, tau_err *err) {
	const char *line = body;
	tau_str out;
	int rc = TAU_OK;

	tau_str_init(&out);
	while (*line != '\0') {
		const char *line_end = strchr(line, '\n');
		const char *trimmed;
		size_t trimmed_len;

		if (line_end == NULL) {
			line_end = line + strlen(line);
		}
		trim_span(line, (size_t)(line_end - line), &trimmed, &trimmed_len);
		if (trimmed_len != 0) {
			size_t take = trimmed_len > 60 ? 60 : trimmed_len;

			rc = tau_str_append(&out, trimmed, take, err);
			if (rc == TAU_OK && trimmed_len > 60) {
				rc = tau_str_append_cstr(&out, "...", err);
			}
			break;
		}
		line = *line_end == '\0' ? line_end : line_end + 1;
	}
	if (rc != TAU_OK) {
		tau_str_free(&out);
		return NULL;
	}
	if (out.data == NULL) {
		return dup_span("", 0, err);
	}
	return out.data;
}

static void template_free(tau_prompt_template *template) {
	if (template == NULL) {
		return;
	}
	free(template->name);
	free(template->description);
	free(template->argument_hint);
	free(template->content);
	free(template->file_path);
	memset(template, 0, sizeof(*template));
}

void tau_prompt_templates_init(tau_prompt_templates *templates) {
	if (templates != NULL) {
		memset(templates, 0, sizeof(*templates));
	}
}

void tau_prompt_templates_free(tau_prompt_templates *templates) {
	size_t i;

	if (templates == NULL) {
		return;
	}
	for (i = 0; i < templates->len; i++) {
		template_free(&templates->items[i]);
	}
	free(templates->items);
	memset(templates, 0, sizeof(*templates));
}

static int templates_append(tau_prompt_templates *templates, tau_prompt_template *template,
							tau_err *err) {
	if (templates->len == templates->cap) {
		size_t next_cap = templates->cap == 0 ? 8 : templates->cap * 2;
		tau_prompt_template *next;

		if (next_cap < templates->cap ||
			next_cap > SIZE_MAX / sizeof(*next)) {
			tau_err_set(err, TAU_ERR_NOMEM, "prompts", "too many prompt templates");
			return TAU_ERR_NOMEM;
		}
		next = (tau_prompt_template *)realloc(templates->items,
											  next_cap * sizeof(*next));
		if (next == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "prompts",
						"out of memory growing prompt templates");
			return TAU_ERR_NOMEM;
		}
		templates->items = next;
		templates->cap = next_cap;
	}
	templates->items[templates->len] = *template;
	templates->len++;
	memset(template, 0, sizeof(*template));
	return TAU_OK;
}

static int load_template_file(const char *path, tau_prompt_templates *templates, tau_err *err) {
	tau_buf buf;
	tau_str normalized;
	tau_str body;
	tau_str base;
	tau_prompt_template template;
	char *description = NULL;
	char *argument_hint = NULL;
	int rc;

	tau_buf_init(&buf);
	tau_str_init(&normalized);
	tau_str_init(&body);
	tau_str_init(&base);
	memset(&template, 0, sizeof(template));
	rc = tau_fs_read_file(path, &buf, err);
	if (rc == TAU_OK) {
		rc = normalize_text((const char *)buf.data, buf.len, &normalized, err);
	}
	if (rc == TAU_OK) {
		rc = parse_frontmatter(normalized.data != NULL ? normalized.data : "",
							   &description, &argument_hint, &body, err);
	}
	if (rc == TAU_OK) {
		rc = tau_path_basename(path, &base, err);
	}
	if (rc == TAU_OK && base.len >= 3 &&
		strcmp(base.data + base.len - 3, ".md") == 0) {
		base.data[base.len - 3] = '\0';
		base.len -= 3;
	}
	if (rc == TAU_OK) {
		template.name = dup_span(base.data != NULL ? base.data : "", base.len, err);
		template.file_path = dup_span(path, strlen(path), err);
		template.content = dup_span(body.data != NULL ? body.data : "", body.len, err);
		if (description != NULL && description[0] != '\0') {
			template.description = description;
			description = NULL;
		} else {
			template.description = fallback_description(body.data != NULL ? body.data : "",
														err);
		}
		if (argument_hint != NULL && argument_hint[0] != '\0') {
			template.argument_hint = argument_hint;
			argument_hint = NULL;
		}
		if (template.name == NULL || template.file_path == NULL || template.content == NULL ||
			template.description == NULL) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	if (rc == TAU_OK && template.name[0] != '\0') {
		rc = templates_append(templates, &template, err);
	}
	free(description);
	free(argument_hint);
	template_free(&template);
	tau_str_free(&base);
	tau_str_free(&body);
	tau_str_free(&normalized);
	tau_buf_free(&buf);
	return rc;
}

static int load_template_dir(const char *dir, tau_prompt_templates *templates, tau_err *err) {
	tau_fs_dir_entry *entries = NULL;
	size_t count = 0;
	size_t i;
	int rc;

	if (dir == NULL || !tau_fs_is_dir(dir)) {
		return TAU_OK;
	}
	rc = tau_fs_list_dir(dir, &entries, &count, err);
	if (rc != TAU_OK) {
		return rc;
	}
	for (i = 0; i < count; i++) {
		tau_str path;

		if (entries[i].is_dir || !ends_with(entries[i].name, ".md")) {
			continue;
		}
		tau_str_init(&path);
		rc = tau_path_join(&path, dir, entries[i].name, err);
		if (rc == TAU_OK && tau_fs_exists(path.data)) {
			rc = load_template_file(path.data, templates, err);
		}
		tau_str_free(&path);
		if (rc != TAU_OK) {
			break;
		}
	}
	tau_fs_dir_entries_free(entries, count);
	return rc;
}

static int resolve_input_path(const char *cwd, const char *raw, tau_str *out, tau_err *err) {
	tau_str expanded;
	int rc;

	tau_str_init(&expanded);
	rc = tau_path_expand_tilde(raw, &expanded, err);
	if (rc != TAU_OK) {
		tau_str_free(&expanded);
		return rc;
	}
	if (expanded.len == 0 && cwd != NULL) {
		rc = tau_str_set(out, cwd, strlen(cwd), err);
	} else if (!tau_path_is_absolute(expanded.data) && cwd != NULL) {
		rc = tau_path_join(out, cwd, expanded.data, err);
	} else {
		rc = tau_str_set(out, expanded.data != NULL ? expanded.data : "", expanded.len, err);
	}
	tau_str_free(&expanded);
	return rc;
}

static int prompt_templates_load(const char *cwd, const char *agent_dir,
								 const char *const *paths, size_t path_count,
								 bool include_defaults, bool project_trusted,
								 tau_prompt_templates *out, tau_err *err) {
	size_t i;
	int rc = TAU_OK;

	if (out == NULL || (path_count != 0 && paths == NULL)) {
		tau_err_set(err, TAU_ERR_INVALID, "prompts", "invalid loader arguments");
		return TAU_ERR_INVALID;
	}
	tau_prompt_templates_init(out);
	if (include_defaults && agent_dir != NULL) {
		tau_str dir;

		tau_str_init(&dir);
		rc = tau_path_join(&dir, agent_dir, "prompts", err);
		if (rc == TAU_OK) {
			rc = load_template_dir(dir.data, out, err);
		}
		tau_str_free(&dir);
	}
	if (rc == TAU_OK && include_defaults && project_trusted && cwd != NULL) {
		tau_str dir;

		tau_str_init(&dir);
		rc = tau_path_join(&dir, cwd, ".pi", err);
		if (rc == TAU_OK) {
			rc = tau_path_join(&dir, dir.data, "prompts", err);
		}
		if (rc == TAU_OK) {
			rc = load_template_dir(dir.data, out, err);
		}
		tau_str_free(&dir);
	}
	for (i = 0; rc == TAU_OK && i < path_count; i++) {
		tau_str path;

		tau_str_init(&path);
		rc = resolve_input_path(cwd, paths[i], &path, err);
		if (rc == TAU_OK && tau_fs_is_dir(path.data)) {
			rc = load_template_dir(path.data, out, err);
		} else if (rc == TAU_OK && tau_fs_exists(path.data) &&
				   ends_with(path.data, ".md")) {
			rc = load_template_file(path.data, out, err);
		}
		tau_str_free(&path);
	}
	if (rc != TAU_OK) {
		tau_prompt_templates_free(out);
	}
	return rc;
}

int tau_prompt_templates_load(const char *cwd, const char *agent_dir,
							  const char *const *paths, size_t path_count,
							  bool include_defaults, tau_prompt_templates *out,
							  tau_err *err) {
	return prompt_templates_load(cwd, agent_dir, paths, path_count, include_defaults, true, out,
							 err);
}

int tau_prompt_templates_load_trusted(const char *cwd, const char *agent_dir,
									  const char *const *paths, size_t path_count,
									  bool include_defaults, bool project_trusted,
									  tau_prompt_templates *out, tau_err *err) {
	return prompt_templates_load(cwd, agent_dir, paths, path_count, include_defaults,
								 project_trusted, out, err);
}

static void arg_list_init(arg_list *args) {
	memset(args, 0, sizeof(*args));
}

static void arg_list_free(arg_list *args) {
	size_t i;

	for (i = 0; i < args->len; i++) {
		free(args->items[i]);
	}
	free(args->items);
	memset(args, 0, sizeof(*args));
}

static int arg_list_push(arg_list *args, const char *data, size_t len, tau_err *err) {
	if (args->len == args->cap) {
		size_t next_cap = args->cap == 0 ? 8 : args->cap * 2;
		char **next;

		if (next_cap < args->cap || next_cap > SIZE_MAX / sizeof(*next)) {
			tau_err_set(err, TAU_ERR_NOMEM, "prompts", "too many arguments");
			return TAU_ERR_NOMEM;
		}
		next = (char **)realloc(args->items, next_cap * sizeof(*next));
		if (next == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "prompts", "out of memory growing arguments");
			return TAU_ERR_NOMEM;
		}
		args->items = next;
		args->cap = next_cap;
	}
	args->items[args->len] = dup_span(data, len, err);
	if (args->items[args->len] == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	args->len++;
	return TAU_OK;
}

static int parse_args(const char *text, arg_list *args, tau_err *err) {
	tau_str current;
	char quote = '\0';
	bool has_token = false;
	const char *p;
	int rc = TAU_OK;

	tau_str_init(&current);
	for (p = text; *p != '\0' && rc == TAU_OK; p++) {
		char ch = *p;

		if (quote != '\0') {
			if (ch == quote) {
				quote = '\0';
			} else {
				rc = tau_str_append(&current, &ch, 1, err);
			}
		} else if (ch == '"' || ch == '\'') {
			quote = ch;
			has_token = true;
		} else if (isspace((unsigned char)ch)) {
			if (has_token) {
				rc = arg_list_push(args, current.data != NULL ? current.data : "",
								   current.len, err);
				tau_str_clear(&current);
				has_token = false;
			}
		} else {
			rc = tau_str_append(&current, &ch, 1, err);
			has_token = true;
		}
	}
	if (rc == TAU_OK && has_token) {
		rc = arg_list_push(args, current.data != NULL ? current.data : "", current.len, err);
	}
	tau_str_free(&current);
	return rc;
}

static bool parse_size_span(const char *text, size_t len, size_t *out) {
	size_t value = 0;
	size_t i;

	if (len == 0) {
		return false;
	}
	for (i = 0; i < len; i++) {
		size_t digit;

		if (!isdigit((unsigned char)text[i])) {
			return false;
		}
		digit = (size_t)(text[i] - '0');
		if (value > (SIZE_MAX - digit) / 10) {
			return false;
		}
		value = value * 10 + digit;
	}
	*out = value;
	return true;
}

static int append_all_args(tau_str *out, const tau_str *all, tau_err *err) {
	if (all->data == NULL || all->len == 0) {
		return TAU_OK;
	}
	return tau_str_append(out, all->data, all->len, err);
}

static int append_arg_slice(tau_str *out, const arg_list *args, size_t start, size_t count,
							tau_err *err) {
	size_t i;
	size_t end;

	if (start > args->len) {
		start = args->len;
	}
	end = start + count;
	if (end < start || end > args->len) {
		end = args->len;
	}
	for (i = start; i < end; i++) {
		if (i != start) {
			if (tau_str_append(out, " ", 1, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		}
		if (tau_str_append(out, args->items[i], strlen(args->items[i]), err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	return TAU_OK;
}

static int substitute_args(const char *content, const arg_list *args, const tau_str *all,
						   tau_str *out, tau_err *err) {
	const char *p = content;

	while (*p != '\0') {
		if (*p != '$') {
			if (tau_str_append(out, p, 1, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			p++;
			continue;
		}
		if (p[1] == '{') {
			const char *close = strchr(p + 2, '}');

			if (close != NULL) {
				const char *inside = p + 2;
				size_t inside_len = (size_t)(close - inside);
				bool handled = false;

				{
					size_t digits = 0;
					size_t index;

					while (digits < inside_len &&
						   isdigit((unsigned char)inside[digits])) {
						digits++;
					}
					if (digits != 0 && digits + 1 < inside_len &&
						inside[digits] == ':' && inside[digits + 1] == '-' &&
						parse_size_span(inside, digits, &index)) {
						const char *fallback = inside + digits + 2;
						size_t fallback_len = inside_len - digits - 2;

						if (index > 0 && index <= args->len &&
							args->items[index - 1][0] != '\0') {
							if (tau_str_append(out, args->items[index - 1],
											   strlen(args->items[index - 1]),
											   err) != TAU_OK) {
								return err != NULL ? err->code : TAU_ERR_NOMEM;
							}
						} else if (tau_str_append(out, fallback, fallback_len,
												  err) != TAU_OK) {
							return err != NULL ? err->code : TAU_ERR_NOMEM;
						}
						handled = true;
					}
				}
				if (!handled && inside_len >= 3 && inside[0] == '@' &&
					inside[1] == ':' && inside[2] == '-') {
					const char *fallback = inside + 3;
					size_t fallback_len = inside_len - 3;

					if (all->len == 0) {
						if (tau_str_append(out, fallback, fallback_len, err) != TAU_OK) {
							return err != NULL ? err->code : TAU_ERR_NOMEM;
						}
					} else if (append_all_args(out, all, err) != TAU_OK) {
						return err != NULL ? err->code : TAU_ERR_NOMEM;
					}
					handled = true;
				}
				if (!handled && inside_len >= 11 &&
					strncmp(inside, "ARGUMENTS:-", 11) == 0) {
					const char *fallback = inside + 11;
					size_t fallback_len = inside_len - 11;

					if (all->len == 0) {
						if (tau_str_append(out, fallback, fallback_len, err) != TAU_OK) {
							return err != NULL ? err->code : TAU_ERR_NOMEM;
						}
					} else if (append_all_args(out, all, err) != TAU_OK) {
						return err != NULL ? err->code : TAU_ERR_NOMEM;
					}
					handled = true;
				}
				if (!handled && inside_len >= 2 && inside[0] == '@' &&
					inside[1] == ':') {
					const char *spec = inside + 2;
					size_t spec_len = inside_len - 2;
					size_t number_len = 0;
					size_t start;

					while (number_len < spec_len &&
						   isdigit((unsigned char)spec[number_len])) {
						number_len++;
					}
					if (number_len != 0 && parse_size_span(spec, number_len, &start)) {
						size_t first = start > 0 ? start - 1 : 0;

						if (number_len == spec_len) {
							if (append_arg_slice(out, args, first, SIZE_MAX, err) !=
								TAU_OK) {
								return err != NULL ? err->code : TAU_ERR_NOMEM;
							}
							handled = true;
						} else if (spec[number_len] == ':') {
							size_t length_len = 0;
							size_t length;

							while (number_len + 1 + length_len < spec_len &&
								   isdigit((unsigned char)
											   spec[number_len + 1 + length_len])) {
								length_len++;
							}
							if (length_len != 0 &&
								number_len + 1 + length_len == spec_len &&
								parse_size_span(spec + number_len + 1, length_len,
												&length)) {
								if (append_arg_slice(out, args, first, length, err) !=
									TAU_OK) {
									return err != NULL ? err->code : TAU_ERR_NOMEM;
								}
								handled = true;
							}
						}
					}
				}
				if (!handled) {
					if (tau_str_append(out, p, (size_t)(close - p) + 1, err) != TAU_OK) {
						return err != NULL ? err->code : TAU_ERR_NOMEM;
					}
				}
				p = close + 1;
				continue;
			}
			if (tau_str_append(out, "$", 1, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			p++;
			continue;
		}
		if (strncmp(p + 1, "ARGUMENTS", 9) == 0) {
			if (append_all_args(out, all, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			p += 10;
			continue;
		}
		if (p[1] == '@') {
			if (append_all_args(out, all, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			p += 2;
			continue;
		}
		if (isdigit((unsigned char)p[1])) {
			const char *digits = p + 1;
			size_t count = 0;
			size_t index;

			while (isdigit((unsigned char)digits[count])) {
				count++;
			}
			if (parse_size_span(digits, count, &index) && index > 0 &&
				index <= args->len) {
				if (tau_str_append(out, args->items[index - 1],
								   strlen(args->items[index - 1]), err) != TAU_OK) {
					return err != NULL ? err->code : TAU_ERR_NOMEM;
				}
			}
			p = digits + count;
			continue;
		}
		if (tau_str_append(out, "$", 1, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		p++;
	}
	return TAU_OK;
}

int tau_prompt_expand(const char *text, const tau_prompt_templates *templates, tau_str *out,
					  bool *expanded, tau_err *err) {
	const tau_prompt_template *found = NULL;
	const char *name;
	const char *args_start;
	size_t name_len = 0;
	size_t i;
	arg_list args;
	tau_str all;
	int rc;

	if (out == NULL || expanded == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "prompts", "null output");
		return TAU_ERR_INVALID;
	}
	tau_str_clear(out);
	*expanded = false;
	if (text == NULL || text[0] != '/' || templates == NULL) {
		return TAU_OK;
	}
	name = text + 1;
	while (name[name_len] != '\0' && !isspace((unsigned char)name[name_len])) {
		name_len++;
	}
	if (name_len == 0) {
		return TAU_OK;
	}
	for (i = 0; i < templates->len; i++) {
		if (strlen(templates->items[i].name) == name_len &&
			strncmp(templates->items[i].name, name, name_len) == 0) {
			found = &templates->items[i];
			break;
		}
	}
	if (found == NULL) {
		return TAU_OK;
	}
	args_start = name + name_len;
	while (isspace((unsigned char)*args_start)) {
		args_start++;
	}
	arg_list_init(&args);
	tau_str_init(&all);
	rc = parse_args(args_start, &args, err);
	if (rc == TAU_OK) {
		for (i = 0; i < args.len; i++) {
			if (i != 0) {
				rc = tau_str_append(&all, " ", 1, err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append(&all, args.items[i], strlen(args.items[i]), err);
			}
			if (rc != TAU_OK) {
				break;
			}
		}
	}
	if (rc == TAU_OK) {
		rc = substitute_args(found->content != NULL ? found->content : "", &args, &all,
							 out, err);
	}
	if (rc == TAU_OK && out->data == NULL) {
		rc = tau_str_set(out, "", 0, err);
	}
	if (rc == TAU_OK) {
		*expanded = true;
	}
	tau_str_free(&all);
	arg_list_free(&args);
	return rc;
}
