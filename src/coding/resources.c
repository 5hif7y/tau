#include "coding/resources.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/buf.h"
#include "platform/fs.h"
#include "platform/path.h"

static const char *const context_candidates[] = {
	"AGENTS.override.md",
	"AGENTS.md",
	"AGENTS.MD",
	"CLAUDE.md",
	"CLAUDE.MD",
};

static char *dup_cstr(const char *text, tau_err *err) {
	char *copy;
	size_t len;

	if (text == NULL) {
		return NULL;
	}
	len = strlen(text);
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "resources", "out of memory copying text");
		return NULL;
	}
	memcpy(copy, text, len + 1);
	return copy;
}

static void strip_bom(tau_buf *buf) {
	if (buf->len >= 3 && buf->data[0] == 0xEF && buf->data[1] == 0xBB &&
		buf->data[2] == 0xBF) {
		memmove(buf->data, buf->data + 3, buf->len - 3);
		buf->len -= 3;
	}
}

static int read_text_file(const char *path, tau_str *out, tau_err *err) {
	tau_buf buf;
	int rc;

	tau_buf_init(&buf);
	rc = tau_fs_read_file(path, &buf, err);
	if (rc == TAU_OK) {
		strip_bom(&buf);
		rc = tau_str_set(out, (const char *)buf.data, buf.len, err);
	}
	tau_buf_free(&buf);
	return rc;
}

void tau_context_files_init(tau_context_files *files) {
	if (files == NULL) {
		return;
	}
	memset(files, 0, sizeof(*files));
}

void tau_context_files_free(tau_context_files *files) {
	size_t i;

	if (files == NULL) {
		return;
	}
	for (i = 0; i < files->len; i++) {
		free(files->files[i].path);
		free(files->files[i].content);
	}
	free(files->files);
	files->files = NULL;
	files->len = 0;
}

static bool context_has_path(const tau_context_files *files, const char *path) {
	size_t i;

	for (i = 0; i < files->len; i++) {
		if (strcmp(files->files[i].path, path) == 0) {
			return true;
		}
	}
	return false;
}

static int context_add(tau_context_files *files, tau_context_file *file, tau_err *err) {
	tau_context_file *grown;

	if (files->len >= SIZE_MAX / sizeof(*grown)) {
		tau_err_set(err, TAU_ERR_NOMEM, "resources", "too many context files");
		return TAU_ERR_NOMEM;
	}
	grown = (tau_context_file *)realloc(files->files,
										(files->len + 1) * sizeof(*grown));
	if (grown == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "resources", "out of memory adding context file");
		return TAU_ERR_NOMEM;
	}
	files->files = grown;
	files->files[files->len] = *file;
	files->len++;
	file->path = NULL;
	file->content = NULL;
	return TAU_OK;
}

static int load_context_from_dir(const char *dir, tau_context_file *file, bool *found,
								 tau_err *err) {
	tau_str path;
	size_t i;
	int rc = TAU_OK;

	memset(file, 0, sizeof(*file));
	*found = false;
	tau_str_init(&path);
	for (i = 0; i < sizeof(context_candidates) / sizeof(context_candidates[0]); i++) {
		rc = tau_path_join(&path, dir, context_candidates[i], err);
		if (rc != TAU_OK) {
			break;
		}
		if (tau_fs_exists(path.data) && !tau_fs_is_dir(path.data)) {
			tau_str content;

			tau_str_init(&content);
			rc = read_text_file(path.data, &content, err);
			if (rc == TAU_OK) {
				file->path = dup_cstr(path.data, err);
				if (file->path == NULL) {
					rc = TAU_ERR_NOMEM;
				}
			}
			if (rc == TAU_OK) {
				file->content = dup_cstr(content.data != NULL ? content.data : "", err);
				if (file->content == NULL) {
					rc = TAU_ERR_NOMEM;
				}
			}
			tau_str_free(&content);
			if (rc != TAU_OK) {
				free(file->path);
				free(file->content);
				file->path = NULL;
				file->content = NULL;
			} else {
				*found = true;
			}
			break;
		}
	}
	tau_str_free(&path);
	return rc;
}

static int append_dir(char ***dirs, size_t *count, size_t *cap, const char *dir,
					  tau_err *err) {
	char **grown;
	char *copy;

	if (*count == *cap) {
		size_t next = *cap == 0 ? 8 : *cap * 2;

		if (next < *cap || next > SIZE_MAX / sizeof(*grown)) {
			tau_err_set(err, TAU_ERR_NOMEM, "resources", "too many directories");
			return TAU_ERR_NOMEM;
		}
		grown = (char **)realloc(*dirs, next * sizeof(*grown));
		if (grown == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "resources", "out of memory listing directories");
			return TAU_ERR_NOMEM;
		}
		*dirs = grown;
		*cap = next;
	}
	copy = dup_cstr(dir, err);
	if (copy == NULL) {
		return TAU_ERR_NOMEM;
	}
	(*dirs)[(*count)++] = copy;
	return TAU_OK;
}

static void free_dirs(char **dirs, size_t count) {
	size_t i;

	for (i = 0; i < count; i++) {
		free(dirs[i]);
	}
	free(dirs);
}

int tau_context_files_load(const char *cwd, const char *agent_dir, tau_context_files *files,
						   tau_err *err) {
	tau_str current;
	tau_str parent;
	char **dirs = NULL;
	size_t dir_count = 0;
	size_t dir_cap = 0;
	size_t i;
	int rc = TAU_OK;

	if (cwd == NULL || files == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "resources", "null cwd or context output");
		return TAU_ERR_INVALID;
	}
	if (agent_dir != NULL) {
		tau_context_file file;
		bool found = false;

		rc = load_context_from_dir(agent_dir, &file, &found, err);
		if (rc == TAU_OK && found) {
			rc = context_add(files, &file, err);
		}
		if (rc != TAU_OK) {
			free(file.path);
			free(file.content);
			return rc;
		}
	}
	tau_str_init(&current);
	tau_str_init(&parent);
	rc = tau_path_normalize(cwd, &current, err);
	while (rc == TAU_OK) {
		rc = append_dir(&dirs, &dir_count, &dir_cap, current.data, err);
		if (rc != TAU_OK) {
			break;
		}
		rc = tau_path_dirname(current.data, &parent, err);
		if (rc != TAU_OK || strcmp(parent.data, current.data) == 0) {
			break;
		}
		rc = tau_str_set(&current, parent.data, parent.len, err);
	}
	for (i = dir_count; rc == TAU_OK && i > 0; i--) {
		tau_context_file file;
		bool found = false;

		rc = load_context_from_dir(dirs[i - 1], &file, &found, err);
		if (rc == TAU_OK && found) {
			if (context_has_path(files, file.path)) {
				free(file.path);
				free(file.content);
			} else {
				rc = context_add(files, &file, err);
				if (rc != TAU_OK) {
					free(file.path);
					free(file.content);
				}
			}
		} else if (rc != TAU_OK) {
			free(file.path);
			free(file.content);
		}
	}
	free_dirs(dirs, dir_count);
	tau_str_free(&parent);
	tau_str_free(&current);
	return rc;
}

int tau_prompt_resolve_input(const char *input, tau_str *out, tau_err *err) {
	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "resources", "null prompt output");
		return TAU_ERR_INVALID;
	}
	if (input == NULL || input[0] == '\0') {
		tau_str_clear(out);
		return TAU_OK;
	}
	if (tau_fs_exists(input) && !tau_fs_is_dir(input)) {
		return read_text_file(input, out, err);
	}
	return tau_str_set(out, input, strlen(input), err);
}

static int prompt_file_load(const char *cwd, const char *agent_dir, const char *filename,
							bool project_trusted, tau_str *out, bool *found, tau_err *err) {
	tau_str path;

	if (out == NULL || found == NULL || filename == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "resources", "null prompt file arguments");
		return TAU_ERR_INVALID;
	}
	tau_str_clear(out);
	*found = false;
	tau_str_init(&path);
	if (cwd != NULL && project_trusted) {
		int rc;

		rc = tau_path_join(&path, cwd, ".pi", err);
		if (rc == TAU_OK) {
			rc = tau_path_join(&path, path.data, filename, err);
		}
		if (rc != TAU_OK) {
			tau_str_free(&path);
			return rc;
		}
		if (tau_fs_exists(path.data) && !tau_fs_is_dir(path.data)) {
			int read_rc = read_text_file(path.data, out, err);

			tau_str_free(&path);
			if (read_rc == TAU_OK) {
				*found = true;
			}
			return read_rc;
		}
	}
	if (agent_dir != NULL) {
		int rc;

		rc = tau_path_join(&path, agent_dir, filename, err);
		if (rc != TAU_OK) {
			tau_str_free(&path);
			return rc;
		}
		if (tau_fs_exists(path.data) && !tau_fs_is_dir(path.data)) {
			int read_rc = read_text_file(path.data, out, err);

			tau_str_free(&path);
			if (read_rc == TAU_OK) {
				*found = true;
			}
			return read_rc;
		}
	}
	tau_str_free(&path);
	return TAU_OK;
}

int tau_prompt_file_load(const char *cwd, const char *agent_dir, const char *filename,
						 tau_str *out, bool *found, tau_err *err) {
	return prompt_file_load(cwd, agent_dir, filename, true, out, found, err);
}

int tau_prompt_file_load_trusted(const char *cwd, const char *agent_dir, const char *filename,
								 bool project_trusted, tau_str *out, bool *found, tau_err *err) {
	return prompt_file_load(cwd, agent_dir, filename, project_trusted, out, found, err);
}

static const char *tool_snippet(const char *name) {
	if (strcmp(name, "read") == 0) {
		return "Read file contents";
	}
	if (strcmp(name, "write") == 0) {
		return "Create or overwrite files";
	}
	if (strcmp(name, "edit") == 0) {
		return "Make precise file edits";
	}
	if (strcmp(name, "ls") == 0) {
		return "List directory contents";
	}
	if (strcmp(name, "find") == 0) {
		return "Find files by glob pattern";
	}
	if (strcmp(name, "grep") == 0) {
		return "Search file contents";
	}
	if (strcmp(name, "bash") == 0) {
		return "Run shell commands";
	}
	return "Built-in tool";
}

static bool has_tool(const tau_agent_tool *tools, size_t count, const char *name) {
	size_t i;

	for (i = 0; i < count; i++) {
		if (tools[i].name != NULL && strcmp(tools[i].name, name) == 0) {
			return true;
		}
	}
	return false;
}

static int append_rule(tau_str *rules, const char *rule, tau_err *err) {
	if (tau_str_appendf(rules, err, "- %s\n", rule) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int build_tools_content(const tau_agent_tool *tools, size_t count, tau_str *out,
							   tau_err *err) {
	size_t i;

	if (count == 0) {
		if (tau_str_append_cstr(out, "(none)\n", err) != TAU_OK) {
			return TAU_ERR_NOMEM;
		}
	} else {
		for (i = 0; i < count; i++) {
			const char *name = tools[i].name != NULL ? tools[i].name : "(unnamed)";

			if (tau_str_appendf(out, err, "- %s: %s\n", name, tool_snippet(name)) !=
				TAU_OK) {
				return TAU_ERR_NOMEM;
			}
		}
	}
	return tau_str_append_cstr(
		out,
		"\nIn addition to the tools above, you may have access to other custom "
		"tools depending on the project.",
		err);
}

static int build_rules_content(const tau_agent_tool *tools, size_t count, tau_str *out,
							   tau_err *err) {
	bool has_bash = has_tool(tools, count, "bash");
	bool has_grep = has_tool(tools, count, "grep");
	bool has_find = has_tool(tools, count, "find");
	bool has_ls = has_tool(tools, count, "ls");
	size_t i;

	if (has_bash && !has_grep && !has_find && !has_ls) {
		if (append_rule(out, "Use bash for file operations like ls, rg, find", err) != TAU_OK) {
			return TAU_ERR_NOMEM;
		}
	}
	for (i = 0; i < count; i++) {
		const char *name = tools[i].name;

		if (name == NULL) {
			continue;
		}
		if (strcmp(name, "read") == 0) {
			if (append_rule(out, "Use read to inspect files before editing them", err) !=
				TAU_OK) {
				return TAU_ERR_NOMEM;
			}
		} else if (strcmp(name, "write") == 0) {
			if (append_rule(out, "Use write for new files or complete rewrites", err) !=
				TAU_OK) {
				return TAU_ERR_NOMEM;
			}
		} else if (strcmp(name, "edit") == 0) {
			if (append_rule(out, "Use edit for targeted changes and preserve surrounding code",
							err) != TAU_OK) {
				return TAU_ERR_NOMEM;
			}
		} else if (strcmp(name, "ls") == 0) {
			if (append_rule(out, "Use ls to inspect directories", err) != TAU_OK) {
				return TAU_ERR_NOMEM;
			}
		} else if (strcmp(name, "find") == 0) {
			if (append_rule(out, "Use find to locate files by pattern", err) != TAU_OK) {
				return TAU_ERR_NOMEM;
			}
		} else if (strcmp(name, "grep") == 0) {
			if (append_rule(out, "Use grep to search file contents", err) != TAU_OK) {
				return TAU_ERR_NOMEM;
			}
		} else if (strcmp(name, "bash") == 0) {
			if (append_rule(out, "Use bash for commands not covered by the dedicated tools",
							err) != TAU_OK) {
				return TAU_ERR_NOMEM;
			}
		}
	}
	if (append_rule(out, "Be concise in your responses", err) != TAU_OK ||
		append_rule(out, "Show file paths clearly when working with files", err) != TAU_OK) {
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int append_section(tau_str *out, const char *name, const char *content, size_t len,
						  tau_err *err) {
	if (out->len != 0) {
		if (tau_str_append_cstr(out, "\n\n", err) != TAU_OK) {
			return TAU_ERR_NOMEM;
		}
	}
	if (tau_str_appendf(out, err, "<%s>\n", name) != TAU_OK) {
		return TAU_ERR_NOMEM;
	}
	if (tau_str_append(out, content, len, err) != TAU_OK) {
		return TAU_ERR_NOMEM;
	}
	if (len == 0 || content[len - 1] != '\n') {
		if (tau_str_append_cstr(out, "\n", err) != TAU_OK) {
			return TAU_ERR_NOMEM;
		}
	}
	if (tau_str_appendf(out, err, "</%s>", name) != TAU_OK) {
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int append_context_section(tau_str *out, const tau_context_files *context,
								  tau_err *err) {
	tau_str content;
	size_t i;
	int rc = TAU_OK;

	tau_str_init(&content);
	rc = tau_str_append_cstr(&content, "Project-specific instructions and guidelines:",
							 err);
	for (i = 0; rc == TAU_OK && i < context->len; i++) {
		const char *path = context->files[i].path != NULL ? context->files[i].path : "";
		const char *text = context->files[i].content != NULL ? context->files[i].content : "";
		size_t len = strlen(text);

		rc = tau_str_appendf(&content, err, "\n\n<project_instructions path=\"%s\">\n",
							 path);
		if (rc == TAU_OK) {
			rc = tau_str_append(&content, text, len, err);
		}
		if (rc == TAU_OK && (len == 0 || text[len - 1] != '\n')) {
			rc = tau_str_append_cstr(&content, "\n", err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(&content, "</project_instructions>", err);
		}
	}
	if (rc == TAU_OK) {
		rc = append_section(out, "project_context", content.data != NULL ? content.data : "",
							content.len, err);
	}
	tau_str_free(&content);
	return rc;
}

static int append_skills_section(tau_str *out, const tau_skills *skills,
								 const tau_agent_tool *tools, size_t tool_count, tau_err *err) {
	const char *reader = NULL;
	tau_str content;
	int rc;

	if (skills == NULL) {
		return TAU_OK;
	}
	if (has_tool(tools, tool_count, "read")) {
		reader = "read";
	} else if (has_tool(tools, tool_count, "bash")) {
		reader = "bash";
	}
	if (reader == NULL) {
		return TAU_OK;
	}
	tau_str_init(&content);
	rc = tau_skills_format_prompt(skills, reader, &content, err);
	if (rc == TAU_OK && content.len != 0) {
		rc = append_section(out, "skills", content.data != NULL ? content.data : "",
							content.len, err);
	}
	tau_str_free(&content);
	return rc;
}

int tau_system_prompt_build(const char *custom_prompt, const char *append_prompt,
							const tau_context_files *context, const tau_skills *skills,
							const tau_agent_tool *tools, size_t tool_count, const char *cwd,
							tau_str *out, tau_err *err) {
	tau_str content;
	bool custom = custom_prompt != NULL && custom_prompt[0] != '\0';
	int rc = TAU_OK;

	if (out == NULL || cwd == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "resources", "null prompt output or cwd");
		return TAU_ERR_INVALID;
	}
	tau_str_clear(out);
	if (custom) {
		rc = tau_str_append_cstr(out, custom_prompt, err);
	} else {
		rc = tau_str_append_cstr(
			out,
			"You are an expert coding assistant operating inside tau, a coding agent harness. "
			"You help users by reading files, executing commands, editing code, and writing new files.",
			err);
	}
	tau_str_init(&content);
	if (rc == TAU_OK && !custom) {
		rc = build_tools_content(tools, tool_count, &content, err);
		if (rc == TAU_OK) {
			rc = append_section(out, "tools", content.data != NULL ? content.data : "",
								content.len, err);
		}
		tau_str_clear(&content);
	}
	if (rc == TAU_OK && !custom) {
		rc = build_rules_content(tools, tool_count, &content, err);
		if (rc == TAU_OK) {
			rc = append_section(out, "rules", content.data != NULL ? content.data : "",
								content.len, err);
		}
		tau_str_clear(&content);
	}
	if (rc == TAU_OK && append_prompt != NULL && append_prompt[0] != '\0') {
		rc = append_section(out, "addendum", append_prompt, strlen(append_prompt), err);
	}
	if (rc == TAU_OK && context != NULL && context->len != 0) {
		rc = append_context_section(out, context, err);
	}
	if (rc == TAU_OK) {
		rc = append_skills_section(out, skills, tools, tool_count, err);
	}
	if (rc == TAU_OK) {
		rc = append_section(out, "cwd", cwd, strlen(cwd), err);
	}
	tau_str_free(&content);
	return rc;
}
