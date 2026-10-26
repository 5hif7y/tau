#include "coding/settings.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ai/model.h"
#include "core/buf.h"
#include "core/json.h"
#include "platform/fs.h"
#include "platform/path.h"

#define TAU_SETTINGS_DEFAULT_COMPACTION_RESERVE 16384u
#define TAU_SETTINGS_DEFAULT_COMPACTION_KEEP 20000u

static char *dup_cstr(const char *text, tau_err *err) {
	char *copy;
	size_t len;

	if (text == NULL) {
		return NULL;
	}
	len = strlen(text);
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "settings", "out of memory copying setting");
		return NULL;
	}
	memcpy(copy, text, len + 1);
	return copy;
}

static int set_string(char **target, const char *value, tau_err *err) {
	char *copy = dup_cstr(value, err);

	if (copy == NULL) {
		return TAU_ERR_NOMEM;
	}
	free(*target);
	*target = copy;
	return TAU_OK;
}

static void free_strings(char **items, size_t count) {
	size_t i;

	for (i = 0; i < count; i++) {
		free(items[i]);
	}
	free(items);
}

static const char *const builtin_tool_names[] = {
	"read", "bash", "edit", "write", "ls", "find", "grep",
};

static bool tool_list_has(char **items, size_t count, const char *name) {
	size_t i;

	for (i = 0; i < count; i++) {
		if (strcmp(items[i], name) == 0) {
			return true;
		}
	}
	return false;
}

static int tool_list_append(char ***items, size_t *count, const char *name, tau_err *err) {
	char **grown;
	char *copy;

	if (*count >= SIZE_MAX / sizeof(*grown)) {
		tau_err_set(err, TAU_ERR_NOMEM, "settings", "too many default tools");
		return TAU_ERR_NOMEM;
	}
	grown = (char **)realloc(*items, (*count + 1) * sizeof(*grown));
	if (grown == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "settings", "out of memory resolving default tools");
		return TAU_ERR_NOMEM;
	}
	*items = grown;
	copy = dup_cstr(name, err);
	if (copy == NULL) {
		return TAU_ERR_NOMEM;
	}
	(*items)[(*count)++] = copy;
	return TAU_OK;
}

static void tool_list_remove(char **items, size_t *count, const char *name) {
	size_t i;

	for (i = 0; i < *count; i++) {
		if (strcmp(items[i], name) == 0) {
			free(items[i]);
			if (i + 1 < *count) {
				memmove(&items[i], &items[i + 1], (*count - i - 1) * sizeof(*items));
			}
			(*count)--;
			return;
		}
	}
}

static int resolve_default_tools(tau_settings *settings, tau_err *err) {
	char **resolved = NULL;
	size_t resolved_count = 0;
	size_t i;
	bool has_modifier = false;
	bool has_plain = false;
	int rc = TAU_OK;

	for (i = 0; i < settings->default_tool_count; i++) {
		if (settings->default_tools[i][0] == '+' ||
			settings->default_tools[i][0] == '-') {
			has_modifier = true;
		} else {
			has_plain = true;
		}
	}
	if (!has_modifier) {
		return TAU_OK;
	}
	if (has_plain) {
		for (i = 0; i < settings->default_tool_count && rc == TAU_OK; i++) {
			if (settings->default_tools[i][0] != '+' &&
				settings->default_tools[i][0] != '-') {
				rc = tool_list_append(&resolved, &resolved_count,
									  settings->default_tools[i], err);
			}
		}
	} else {
		for (i = 0; i < sizeof(builtin_tool_names) / sizeof(builtin_tool_names[0]) &&
					rc == TAU_OK;
			 i++) {
			rc = tool_list_append(&resolved, &resolved_count, builtin_tool_names[i], err);
		}
	}
	for (i = 0; i < settings->default_tool_count && rc == TAU_OK; i++) {
		const char *entry = settings->default_tools[i];
		const char *name = entry + 1;

		if (entry[0] == '+' && name[0] != '\0' &&
			!tool_list_has(resolved, resolved_count, name)) {
			rc = tool_list_append(&resolved, &resolved_count, name, err);
		} else if (entry[0] == '-' && name[0] != '\0') {
			tool_list_remove(resolved, &resolved_count, name);
		}
	}
	if (rc != TAU_OK) {
		free_strings(resolved, resolved_count);
		return rc;
	}
	free_strings(settings->default_tools, settings->default_tool_count);
	settings->default_tools = resolved;
	settings->default_tool_count = resolved_count;
	return TAU_OK;
}

static bool all_modifiers(char **items, size_t count) {
	size_t i;

	if (count == 0) {
		return false;
	}
	for (i = 0; i < count; i++) {
		if (items[i][0] != '+' && items[i][0] != '-') {
			return false;
		}
	}
	return true;
}

static int set_default_tools(tau_settings *settings, const tau_json *json, tau_err *err) {
	char **items = NULL;
	size_t count;
	size_t i;

	if (!tau_json_has_key(json, "defaultTools")) {
		return TAU_OK;
	}
	count = tau_json_get_array_len(json, "defaultTools");
	if (count == 0) {
		return TAU_OK;
	}
	if (count > SIZE_MAX / sizeof(*items)) {
		tau_err_set(err, TAU_ERR_INVALID, "settings", "too many default tools");
		return TAU_ERR_INVALID;
	}
	items = (char **)calloc(count, sizeof(*items));
	if (items == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "settings", "out of memory reading default tools");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < count; i++) {
		const char *name = tau_json_get_array_str(json, "defaultTools", i);

		if (name == NULL) {
			tau_err_set(err, TAU_ERR_INVALID, "settings",
						"defaultTools must contain only strings");
			free_strings(items, count);
			return TAU_ERR_INVALID;
		}
		items[i] = dup_cstr(name, err);
		if (items[i] == NULL) {
			free_strings(items, count);
			return TAU_ERR_NOMEM;
		}
	}
	if (all_modifiers(items, count) && settings->default_tool_count != 0) {
		char **grown;
		size_t old_count = settings->default_tool_count;

		if (count > SIZE_MAX - old_count ||
			old_count + count > SIZE_MAX / sizeof(*grown)) {
			tau_err_set(err, TAU_ERR_INVALID, "settings", "too many default tools");
			free_strings(items, count);
			return TAU_ERR_INVALID;
		}
		grown = (char **)realloc(settings->default_tools,
								 (old_count + count) * sizeof(*grown));
		if (grown == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "settings",
						"out of memory merging default tools");
			free_strings(items, count);
			return TAU_ERR_NOMEM;
		}
		settings->default_tools = grown;
		for (i = 0; i < count; i++) {
			settings->default_tools[old_count + i] = items[i];
		}
		settings->default_tool_count = old_count + count;
		free(items);
		return TAU_OK;
	}
	free_strings(settings->default_tools, settings->default_tool_count);
	settings->default_tools = items;
	settings->default_tool_count = count;
	return TAU_OK;
}

static int apply_settings(tau_settings *settings, const tau_json *json, bool global_scope,
						  tau_err *err) {
	const char *value;
	bool flag;
	int64_t number;

	value = tau_json_get_str(json, "defaultProvider");
	if (value != NULL) {
		int rc = set_string(&settings->default_provider, value, err);

		if (rc != TAU_OK) {
			return rc;
		}
	}
	value = tau_json_get_str(json, "defaultModel");
	if (value != NULL) {
		int rc = set_string(&settings->default_model, value, err);

		if (rc != TAU_OK) {
			return rc;
		}
	}
	if (tau_json_has_key(json, "defaultThinkingLevel")) {
		value = tau_json_get_str(json, "defaultThinkingLevel");
		if (value == NULL || !tau_ai_thinking_level_valid(value)) {
			tau_err_set(err, TAU_ERR_INVALID, "settings",
						"invalid defaultThinkingLevel");
			return TAU_ERR_INVALID;
		}
		if (set_string(&settings->default_thinking_level, value, err) != TAU_OK) {
			return TAU_ERR_NOMEM;
		}
	}
	if (set_default_tools(settings, json, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_INVALID;
	}
	if (tau_json_get_nested_bool(json, "compaction", "enabled", &flag)) {
		settings->compaction_enabled = flag;
	}
	if (tau_json_get_nested_int(json, "compaction", "reserveTokens", &number)) {
		if (number < 0 || (uintmax_t)number > SIZE_MAX) {
			tau_err_set(err, TAU_ERR_INVALID, "settings",
						"invalid compaction.reserveTokens");
			return TAU_ERR_INVALID;
		}
		settings->compaction_reserve_tokens = (size_t)number;
	}
	if (tau_json_get_nested_int(json, "compaction", "keepRecentTokens", &number)) {
		if (number < 0 || (uintmax_t)number > SIZE_MAX) {
			tau_err_set(err, TAU_ERR_INVALID, "settings",
						"invalid compaction.keepRecentTokens");
			return TAU_ERR_INVALID;
		}
		settings->compaction_keep_recent_tokens = (size_t)number;
	}
	if (global_scope) {
		value = tau_json_get_str(json, "defaultProjectTrust");
		if (value != NULL) {
			if (strcmp(value, "always") == 0) {
				settings->default_project_trust = TAU_PROJECT_TRUST_ALWAYS;
			} else if (strcmp(value, "never") == 0) {
				settings->default_project_trust = TAU_PROJECT_TRUST_NEVER;
			} else {
				settings->default_project_trust = TAU_PROJECT_TRUST_ASK;
			}
		}
	}
	return TAU_OK;
}

static void strip_bom(tau_buf *buf) {
	if (buf->len >= 3 && buf->data[0] == 0xEF && buf->data[1] == 0xBB &&
		buf->data[2] == 0xBF) {
		memmove(buf->data, buf->data + 3, buf->len - 3);
		buf->len -= 3;
	}
}

static int load_settings_file(const char *path, tau_json *json, bool *found, tau_err *err) {
	tau_buf buf;
	tau_err parse_err;
	int rc;

	*found = false;
	if (!tau_fs_exists(path) || tau_fs_is_dir(path)) {
		return TAU_OK;
	}
	*found = true;
	tau_buf_init(&buf);
	rc = tau_fs_read_file(path, &buf, err);
	if (rc == TAU_OK) {
		strip_bom(&buf);
		tau_err_clear(&parse_err);
		rc = tau_json_parse(json, (const char *)buf.data, buf.len, &parse_err);
		if (rc != TAU_OK) {
			tau_err_set(err, rc, "settings", "invalid settings file %s: %s", path,
						parse_err.message);
		}
	}
	tau_buf_free(&buf);
	return rc;
}

void tau_settings_init(tau_settings *settings) {
	if (settings == NULL) {
		return;
	}
	memset(settings, 0, sizeof(*settings));
	settings->compaction_enabled = true;
	settings->compaction_reserve_tokens = TAU_SETTINGS_DEFAULT_COMPACTION_RESERVE;
	settings->compaction_keep_recent_tokens = TAU_SETTINGS_DEFAULT_COMPACTION_KEEP;
	settings->default_project_trust = TAU_PROJECT_TRUST_ASK;
}

void tau_settings_free(tau_settings *settings) {
	if (settings == NULL) {
		return;
	}
	free(settings->default_provider);
	free(settings->default_model);
	free(settings->default_thinking_level);
	free_strings(settings->default_tools, settings->default_tool_count);
	memset(settings, 0, sizeof(*settings));
}

int tau_settings_agent_dir(tau_str *out, tau_err *err) {
	const char *env = getenv("TAU_CODING_AGENT_DIR");
	tau_str home;
	int rc;

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "settings", "null output");
		return TAU_ERR_INVALID;
	}
	if (env == NULL || env[0] == '\0') {
		env = getenv("PI_CODING_AGENT_DIR");
	}
	if (env != NULL && env[0] != '\0') {
		return tau_path_expand_tilde(env, out, err);
	}
	tau_str_init(&home);
	rc = tau_path_home(&home, err);
	if (rc == TAU_OK) {
		rc = tau_path_join(out, home.data, ".pi/agent", err);
	}
	tau_str_free(&home);
	return rc;
}

int tau_settings_load_trusted(const char *cwd, bool project_trusted, tau_settings *settings,
							  tau_err *err) {
	tau_str agent_dir;
	tau_str global_path;
	tau_str project_dir;
	tau_str project_path;
	tau_json json;
	bool found = false;
	int rc;

	if (cwd == NULL || settings == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "settings", "null cwd or settings");
		return TAU_ERR_INVALID;
	}
	tau_settings_free(settings);
	tau_settings_init(settings);
	tau_str_init(&agent_dir);
	tau_str_init(&global_path);
	tau_str_init(&project_dir);
	tau_str_init(&project_path);
	tau_json_init(&json);
	rc = tau_settings_agent_dir(&agent_dir, err);
	if (rc == TAU_OK) {
		rc = tau_path_join(&global_path, agent_dir.data, "settings.json", err);
	}
	if (rc == TAU_OK) {
		rc = load_settings_file(global_path.data, &json, &found, err);
	}
	if (rc == TAU_OK && found) {
		rc = apply_settings(settings, &json, true, err);
	}
	tau_json_free(&json);
	tau_json_init(&json);
	found = false;
	if (rc == TAU_OK && project_trusted) {
		rc = tau_path_join(&project_dir, cwd, ".pi", err);
	}
	if (rc == TAU_OK && project_trusted) {
		rc = tau_path_join(&project_path, project_dir.data, "settings.json", err);
	}
	if (rc == TAU_OK && project_trusted) {
		rc = load_settings_file(project_path.data, &json, &found, err);
	}
	if (rc == TAU_OK && project_trusted && found) {
		rc = apply_settings(settings, &json, false, err);
	}
	if (rc == TAU_OK) {
		rc = resolve_default_tools(settings, err);
	}
	tau_json_free(&json);
	tau_str_free(&project_path);
	tau_str_free(&project_dir);
	tau_str_free(&global_path);
	tau_str_free(&agent_dir);
	return rc;
}

int tau_settings_load(const char *cwd, tau_settings *settings, tau_err *err) {
	return tau_settings_load_trusted(cwd, true, settings, err);
}
