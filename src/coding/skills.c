#include "coding/skills.h"

#include "core/buf.h"
#include "platform/fs.h"
#include "platform/path.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static char *dup_span(const char *data, size_t len, tau_err *err) {
	char *copy;

	if (data == NULL && len != 0) {
		tau_err_set(err, TAU_ERR_INVALID, "skills", "null string");
		return NULL;
	}
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "skills", "out of memory copying string");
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

static int read_text_file(const char *path, tau_str *out, tau_err *err) {
	tau_buf buf;
	int rc;

	tau_buf_init(&buf);
	rc = tau_fs_read_file(path, &buf, err);
	if (rc == TAU_OK) {
		rc = normalize_text((const char *)buf.data, buf.len, out, err);
	}
	tau_buf_free(&buf);
	return rc;
}

static void split_frontmatter(const char *text, const char **yaml, size_t *yaml_len,
							  const char **body, size_t *body_len) {
	const char *body_start = text;

	*yaml = NULL;
	*yaml_len = 0;
	if (strncmp(text, "---", 3) == 0 && text[3] == '\n') {
		const char *end = strstr(text + 3, "\n---");

		if (end != NULL) {
			const char *yaml_start = text + 4;

			*yaml = yaml_start;
			*yaml_len = end > yaml_start ? (size_t)(end - yaml_start) : 0;
			body_start = end + 4;
		}
	}
	trim_span(body_start, strlen(body_start), body, body_len);
}

static char *dup_unquoted(const char *data, size_t len, tau_err *err) {
	if (len >= 2 && ((data[0] == '"' && data[len - 1] == '"') ||
					 (data[0] == '\'' && data[len - 1] == '\''))) {
		data++;
		len -= 2;
	}
	return dup_span(data, len, err);
}

static int parse_fields(const char *text, char **name, char **description, bool *disable,
						tau_err *err) {
	const char *yaml;
	const char *body;
	size_t yaml_len;
	size_t body_len;

	*name = NULL;
	*description = NULL;
	*disable = false;
	split_frontmatter(text, &yaml, &yaml_len, &body, &body_len);
	(void)body;
	(void)body_len;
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
					if (key_len == 4 && strncmp(key, "name", 4) == 0) {
						free(*name);
						*name = dup_unquoted(value, value_len, err);
						if (*name == NULL) {
							goto fail;
						}
					} else if (key_len == 11 &&
							   strncmp(key, "description", 11) == 0) {
						free(*description);
						*description = dup_unquoted(value, value_len, err);
						if (*description == NULL) {
							goto fail;
						}
					} else if (key_len == 24 &&
							   strncmp(key, "disable-model-invocation", 24) == 0) {
						if (value_len == 4 &&
							strncasecmp(value, "true", 4) == 0) {
							*disable = true;
						} else if (value_len == 5 &&
								   strncasecmp(value, "false", 5) == 0) {
							*disable = false;
						}
					}
				}
			}
			line = line_end < yaml_end ? line_end + 1 : yaml_end;
		}
	}
	return TAU_OK;

fail:
	free(*name);
	free(*description);
	*name = NULL;
	*description = NULL;
	return err != NULL ? err->code : TAU_ERR_NOMEM;
}

static void skill_free(tau_skill *skill) {
	if (skill == NULL) {
		return;
	}
	free(skill->name);
	free(skill->description);
	free(skill->file_path);
	free(skill->base_dir);
	memset(skill, 0, sizeof(*skill));
}

void tau_skills_init(tau_skills *skills) {
	if (skills != NULL) {
		memset(skills, 0, sizeof(*skills));
	}
}

void tau_skills_free(tau_skills *skills) {
	size_t i;

	if (skills == NULL) {
		return;
	}
	for (i = 0; i < skills->len; i++) {
		skill_free(&skills->items[i]);
	}
	free(skills->items);
	memset(skills, 0, sizeof(*skills));
}

static bool skill_name_exists(const tau_skills *skills, const char *name) {
	size_t i;

	for (i = 0; i < skills->len; i++) {
		if (strcmp(skills->items[i].name, name) == 0) {
			return true;
		}
	}
	return false;
}

static int skills_append(tau_skills *skills, tau_skill *skill, tau_err *err) {
	tau_skill *grown;

	if (skills->len >= SIZE_MAX / sizeof(*grown)) {
		tau_err_set(err, TAU_ERR_NOMEM, "skills", "too many skills");
		return TAU_ERR_NOMEM;
	}
	grown = (tau_skill *)realloc(skills->items, (skills->len + 1) * sizeof(*grown));
	if (grown == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "skills", "out of memory adding skill");
		return TAU_ERR_NOMEM;
	}
	skills->items = grown;
	skills->items[skills->len] = *skill;
	skills->len++;
	memset(skill, 0, sizeof(*skill));
	return TAU_OK;
}

static int load_skill_from_file(const char *path, tau_skills *skills, tau_err *err) {
	tau_str text;
	tau_str dir;
	tau_str base;
	tau_skill skill;
	char *name = NULL;
	char *description = NULL;
	bool disable = false;
	int rc;

	tau_str_init(&text);
	tau_str_init(&dir);
	tau_str_init(&base);
	memset(&skill, 0, sizeof(skill));
	rc = read_text_file(path, &text, err);
	if (rc == TAU_OK) {
		rc = parse_fields(text.data != NULL ? text.data : "", &name, &description,
						  &disable, err);
	}
	if (rc == TAU_OK && (description == NULL || description[0] == '\0')) {
		goto done;
	}
	if (rc == TAU_OK) {
		rc = tau_path_dirname(path, &dir, err);
	}
	if (rc == TAU_OK && (name == NULL || name[0] == '\0')) {
		free(name);
		name = NULL;
		rc = tau_path_basename(dir.data, &base, err);
		if (rc == TAU_OK) {
			name = dup_span(base.data != NULL ? base.data : "", base.len, err);
			if (name == NULL) {
				rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		}
	}
	if (rc == TAU_OK && (name == NULL || name[0] == '\0')) {
		goto done;
	}
	if (rc == TAU_OK && skill_name_exists(skills, name)) {
		goto done;
	}
	if (rc == TAU_OK) {
		skill.name = name;
		name = NULL;
		skill.description = description;
		description = NULL;
		skill.file_path = dup_span(path, strlen(path), err);
		skill.base_dir = dup_span(dir.data != NULL ? dir.data : "", dir.len, err);
		skill.disable_model_invocation = disable;
		if (skill.file_path == NULL || skill.base_dir == NULL) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	if (rc == TAU_OK) {
		rc = skills_append(skills, &skill, err);
	}

done:
	free(name);
	free(description);
	skill_free(&skill);
	tau_str_free(&base);
	tau_str_free(&dir);
	tau_str_free(&text);
	return rc;
}

static int load_skills_from_dir(const char *dir, tau_skills *skills, tau_err *err) {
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
		if (strcmp(entries[i].name, "SKILL.md") == 0) {
			tau_str path;

			tau_str_init(&path);
			rc = tau_path_join(&path, dir, entries[i].name, err);
			if (rc == TAU_OK && tau_fs_exists(path.data) &&
				!tau_fs_is_dir(path.data)) {
				rc = load_skill_from_file(path.data, skills, err);
				tau_str_free(&path);
				tau_fs_dir_entries_free(entries, count);
				return rc;
			}
			tau_str_free(&path);
			if (rc != TAU_OK) {
				tau_fs_dir_entries_free(entries, count);
				return rc;
			}
		}
	}
	for (i = 0; i < count; i++) {
		tau_str path;

		if (entries[i].name[0] == '.' || strcmp(entries[i].name, "node_modules") == 0) {
			continue;
		}
		tau_str_init(&path);
		rc = tau_path_join(&path, dir, entries[i].name, err);
		if (rc == TAU_OK && tau_fs_is_dir(path.data)) {
			rc = load_skills_from_dir(path.data, skills, err);
		} else if (rc == TAU_OK && tau_fs_exists(path.data) &&
				   ends_with(entries[i].name, ".md")) {
			rc = load_skill_from_file(path.data, skills, err);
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

static int skills_load(const char *cwd, const char *agent_dir, const char *const *paths,
					   size_t path_count, bool include_defaults, bool project_trusted,
					   tau_skills *out, tau_err *err) {
	size_t i;
	int rc = TAU_OK;

	if (out == NULL || (path_count != 0 && paths == NULL)) {
		tau_err_set(err, TAU_ERR_INVALID, "skills", "invalid loader arguments");
		return TAU_ERR_INVALID;
	}
	tau_skills_init(out);
	if (include_defaults && agent_dir != NULL) {
		tau_str dir;

		tau_str_init(&dir);
		rc = tau_path_join(&dir, agent_dir, "skills", err);
		if (rc == TAU_OK) {
			rc = load_skills_from_dir(dir.data, out, err);
		}
		tau_str_free(&dir);
	}
	if (rc == TAU_OK && include_defaults && project_trusted && cwd != NULL) {
		tau_str dir;

		tau_str_init(&dir);
		rc = tau_path_join(&dir, cwd, ".pi", err);
		if (rc == TAU_OK) {
			rc = tau_path_join(&dir, dir.data, "skills", err);
		}
		if (rc == TAU_OK) {
			rc = load_skills_from_dir(dir.data, out, err);
		}
		tau_str_free(&dir);
	}
	for (i = 0; rc == TAU_OK && i < path_count; i++) {
		tau_str path;

		tau_str_init(&path);
		rc = resolve_input_path(cwd, paths[i], &path, err);
		if (rc == TAU_OK && tau_fs_is_dir(path.data)) {
			rc = load_skills_from_dir(path.data, out, err);
		} else if (rc == TAU_OK && tau_fs_exists(path.data) &&
				   ends_with(path.data, ".md")) {
			rc = load_skill_from_file(path.data, out, err);
		}
		tau_str_free(&path);
	}
	if (rc != TAU_OK) {
		tau_skills_free(out);
	}
	return rc;
}

int tau_skills_load(const char *cwd, const char *agent_dir, const char *const *paths,
					size_t path_count, bool include_defaults, tau_skills *out,
					tau_err *err) {
	return skills_load(cwd, agent_dir, paths, path_count, include_defaults, true, out, err);
}

int tau_skills_load_trusted(const char *cwd, const char *agent_dir, const char *const *paths,
							size_t path_count, bool include_defaults, bool project_trusted,
							tau_skills *out, tau_err *err) {
	return skills_load(cwd, agent_dir, paths, path_count, include_defaults, project_trusted, out,
					   err);
}

static int append_xml_escaped(tau_str *out, const char *text, tau_err *err) {
	const char *p = text != NULL ? text : "";

	while (*p != '\0') {
		const char *replacement = NULL;

		switch (*p) {
		case '&':
			replacement = "&amp;";
			break;
		case '<':
			replacement = "&lt;";
			break;
		case '>':
			replacement = "&gt;";
			break;
		case '"':
			replacement = "&quot;";
			break;
		case '\'':
			replacement = "&apos;";
			break;
		default:
			break;
		}
		if (replacement != NULL) {
			if (tau_str_append_cstr(out, replacement, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		} else if (tau_str_append(out, p, 1, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		p++;
	}
	return TAU_OK;
}

int tau_skills_format_prompt(const tau_skills *skills, const char *file_read_tool,
							 tau_str *out, tau_err *err) {
	size_t visible = 0;
	size_t i;
	int rc = TAU_OK;

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "skills", "null prompt output");
		return TAU_ERR_INVALID;
	}
	tau_str_clear(out);
	if (skills == NULL) {
		return TAU_OK;
	}
	for (i = 0; i < skills->len; i++) {
		if (!skills->items[i].disable_model_invocation) {
			visible++;
		}
	}
	if (visible == 0) {
		return TAU_OK;
	}
	rc = tau_str_append_cstr(
		out, "The following skills provide specialized instructions for specific tasks.\n",
		err);
	if (rc == TAU_OK) {
		if (file_read_tool != NULL && strcmp(file_read_tool, "read") == 0) {
			rc = tau_str_append_cstr(
				out,
				"Use the read tool to load a skill's file when the task matches its description.\n",
				err);
		} else if (file_read_tool != NULL && strcmp(file_read_tool, "bash") == 0) {
			rc = tau_str_append_cstr(
				out,
				"Use bash to load a skill's file when the task matches its description.\n",
				err);
		} else {
			rc = tau_str_append_cstr(
				out,
				"Load a skill's file when the task matches its description.\n", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(
			out,
			"When a skill file references a relative path, resolve it against the skill "
			"directory (parent of SKILL.md / dirname of the path) and use that absolute path "
			"in tool commands.\n\n<available_skills>\n",
			err);
	}
	for (i = 0; rc == TAU_OK && i < skills->len; i++) {
		const tau_skill *skill = &skills->items[i];

		if (skill->disable_model_invocation) {
			continue;
		}
		rc = tau_str_append_cstr(out, "  <skill>\n    <name>", err);
		if (rc == TAU_OK) {
			rc = append_xml_escaped(out, skill->name, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(out, "</name>\n    <description>", err);
		}
		if (rc == TAU_OK) {
			rc = append_xml_escaped(out, skill->description, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(out, "</description>\n    <location>", err);
		}
		if (rc == TAU_OK) {
			rc = append_xml_escaped(out, skill->file_path, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(out, "</location>\n  </skill>\n", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(out, "</available_skills>", err);
	}
	return rc;
}

int tau_skill_expand(const char *text, const tau_skills *skills, tau_str *out,
					 bool *expanded, tau_err *err) {
	const tau_skill *found = NULL;
	const char *space;
	const char *name;
	const char *args;
	const char *trimmed_args;
	size_t name_len;
	size_t args_len;
	size_t i;
	tau_str content;
	const char *yaml;
	const char *body;
	size_t yaml_len;
	size_t body_len;
	int rc;

	if (out == NULL || expanded == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "skills", "null output");
		return TAU_ERR_INVALID;
	}
	tau_str_clear(out);
	*expanded = false;
	if (text == NULL || strncmp(text, "/skill:", 7) != 0 || skills == NULL) {
		return TAU_OK;
	}
	space = strchr(text, ' ');
	name = text + 7;
	name_len = space != NULL ? (size_t)(space - name) : strlen(name);
	if (name_len == 0) {
		return TAU_OK;
	}
	for (i = 0; i < skills->len; i++) {
		if (strlen(skills->items[i].name) == name_len &&
			strncmp(skills->items[i].name, name, name_len) == 0) {
			found = &skills->items[i];
			break;
		}
	}
	if (found == NULL) {
		return TAU_OK;
	}
	args = space != NULL ? space + 1 : "";
	trim_span(args, strlen(args), &trimmed_args, &args_len);
	tau_str_init(&content);
	rc = read_text_file(found->file_path, &content, err);
	if (rc == TAU_OK) {
		split_frontmatter(content.data != NULL ? content.data : "", &yaml, &yaml_len,
						  &body, &body_len);
		(void)yaml;
		(void)yaml_len;
		rc = tau_str_append_cstr(out, "<skill name=\"", err);
		if (rc == TAU_OK) {
			rc = append_xml_escaped(out, found->name, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(out, "\" location=\"", err);
		}
		if (rc == TAU_OK) {
			rc = append_xml_escaped(out, found->file_path, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_appendf(out, err, "\">\nReferences are relative to %s.\n\n",
								 found->base_dir != NULL ? found->base_dir : "");
		}
		if (rc == TAU_OK) {
			rc = tau_str_append(out, body, body_len, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(out, "\n</skill>", err);
		}
		if (rc == TAU_OK && args_len != 0) {
			rc = tau_str_append_cstr(out, "\n\n", err);
			if (rc == TAU_OK) {
				rc = tau_str_append(out, trimmed_args, args_len, err);
			}
		}
	}
	if (rc == TAU_OK) {
		*expanded = true;
	}
	tau_str_free(&content);
	return rc;
}
