#include "mcp/mcp.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/base64.h"
#include "core/buf.h"
#include "core/http.h"
#include "core/sched.h"
#include "core/sha256.h"
#include "core/str.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "platform/proc.h"
#include "platform/time.h"

#include "yyjson.h"

#define TAU_MCP_DEFAULT_TIMEOUT_MS 60000u
#define TAU_MCP_MAX_TIMEOUT_SECONDS 4294967.0
#define TAU_MCP_MAX_MESSAGE_BYTES (16u * 1024u * 1024u)
#define TAU_MCP_MAX_HEADER_BYTES (64u * 1024u)
#define TAU_MCP_MAX_LIST_PAGES 1000u
#define TAU_MCP_MAX_TOOL_NAME 64u
#define TAU_MCP_PROTOCOL_VERSION "2025-11-25"

typedef enum {
	TAU_MCP_EXPOSURE_DIRECT,
	TAU_MCP_EXPOSURE_DEFERRED,
	TAU_MCP_EXPOSURE_CODEMODE,
	TAU_MCP_EXPOSURE_HIDDEN
} tau_mcp_exposure;

typedef struct {
	char *pattern;
	tau_mcp_exposure exposure;
} tau_mcp_exposure_override;

typedef struct {
	char *name;
	bool enabled;
	tau_mcp_exposure exposure;
	unsigned timeout_ms;
	char *description;

	bool has_type;
	bool type_is_http;
	bool has_command;
	bool has_args;
	bool has_env;
	bool has_cwd;
	bool has_url;
	bool has_headers;
	bool has_enabled;
	bool has_exposure;
	bool has_timeout;
	bool has_description;
	bool has_tool_exposure;

	char *command;
	char **args;
	size_t arg_count;
	char **env_keys;
	char **env_vals;
	size_t env_count;
	char *cwd;
	char *url;
	char **header_keys;
	char **header_vals;
	size_t header_count;
	tau_mcp_exposure_override *overrides;
	size_t override_count;
} tau_mcp_config;

typedef struct tau_mcp_server {
	tau_mcp_config config;
	bool resources;
	char *session_id;
	char *protocol_version;
	char **http_headers;
	size_t http_header_count;

	pid_t pid;
	int stdin_fd;
	int stdout_fd;
	tau_buf stdout_buf;
	bool eof;
} tau_mcp_server;

typedef struct {
	tau_mcp_manager *manager;
	tau_mcp_server *server;
	char *remote_name;
	char *name;
	char *description;
	char *schema;
} tau_mcp_tool;

struct tau_mcp_manager {
	char *cwd;
	tau_mcp_server **servers;
	size_t server_count;
	size_t server_cap;
	tau_mcp_tool **tools;
	size_t tool_count;
	size_t tool_cap;
	int next_id;
	tau_mcp_warn_fn warn;
	void *warn_ctx;
};

typedef struct {
	yyjson_doc *doc;
	yyjson_val *value;
} tau_mcp_response;

static char *mcp_dup_n(const char *data, size_t len, tau_err *err) {
	char *copy;

	if (data == NULL && len != 0) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "null string");
		return NULL;
	}
	if (len == (size_t)-1) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "string is too large");
		return NULL;
	}
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory");
		return NULL;
	}
	if (len != 0) {
		memcpy(copy, data, len);
	}
	copy[len] = '\0';
	return copy;
}

static char *mcp_dup_cstr(const char *text, tau_err *err) {
	return text != NULL ? mcp_dup_n(text, strlen(text), err) : NULL;
}

static void free_string_list(char **items, size_t count) {
	size_t i;

	for (i = 0; i < count; i++) {
		free(items[i]);
	}
	free(items);
}

static void config_clear_transport(tau_mcp_config *config) {
	free(config->command);
	config->command = NULL;
	config->has_command = false;
	free_string_list(config->args, config->arg_count);
	config->args = NULL;
	config->arg_count = 0;
	config->has_args = false;
	free_string_list(config->env_keys, config->env_count);
	free_string_list(config->env_vals, config->env_count);
	config->env_keys = NULL;
	config->env_vals = NULL;
	config->env_count = 0;
	config->has_env = false;
	free(config->cwd);
	config->cwd = NULL;
	config->has_cwd = false;
	free(config->url);
	config->url = NULL;
	config->has_url = false;
	free_string_list(config->header_keys, config->header_count);
	free_string_list(config->header_vals, config->header_count);
	config->header_keys = NULL;
	config->header_vals = NULL;
	config->header_count = 0;
	config->has_headers = false;
}

static void config_free(tau_mcp_config *config) {
	size_t i;

	if (config == NULL) {
		return;
	}
	free(config->name);
	free(config->description);
	config_clear_transport(config);
	for (i = 0; i < config->override_count; i++) {
		free(config->overrides[i].pattern);
	}
	free(config->overrides);
	memset(config, 0, sizeof(*config));
}

static bool config_is_http(const tau_mcp_config *config) {
	if (config->has_type) {
		return config->type_is_http;
	}
	return config->has_url;
}

static bool valid_server_name(const char *name) {
	const unsigned char *p = (const unsigned char *)name;

	if (name == NULL || name[0] == '\0') {
		return false;
	}
	for (; *p != '\0'; p++) {
		if (!( (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
			   (*p >= '0' && *p <= '9') || *p == '_' || *p == '-')) {
			return false;
		}
	}
	return true;
}

static bool namespace_conflicts(const char *a, const char *b) {
	size_t i;
	size_t len = strlen(a);

	if (len != strlen(b)) {
		return false;
	}
	for (i = 0; i < len; i++) {
		char left = a[i] == '-' ? '_' : a[i];
		char right = b[i] == '-' ? '_' : b[i];

		if (left != right) {
			return false;
		}
	}
	return true;
}

static yyjson_val *json_obj_get(yyjson_val *obj, const char *key) {
	return obj != NULL && yyjson_is_obj(obj) ? yyjson_obj_get(obj, key) : NULL;
}

static const char *json_string(yyjson_val *obj, const char *key) {
	yyjson_val *value = json_obj_get(obj, key);

	return value != NULL && yyjson_is_str(value) ? yyjson_get_str(value) : NULL;
}

static int parse_string_array(yyjson_val *value, char ***out, size_t *out_len, tau_err *err) {
	yyjson_arr_iter iter;
	yyjson_val *item;
	char **items;
	size_t count;
	size_t index = 0;

	*out = NULL;
	*out_len = 0;
	if (!yyjson_is_arr(value)) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "expected an array of strings");
		return TAU_ERR_INVALID;
	}
	count = yyjson_arr_size(value);
	if (count == 0) {
		return TAU_OK;
	}
	items = (char **)calloc(count, sizeof(*items));
	if (items == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory reading array");
		return TAU_ERR_NOMEM;
	}
	yyjson_arr_iter_init(value, &iter);
	while ((item = yyjson_arr_iter_next(&iter)) != NULL) {
		if (!yyjson_is_str(item)) {
			free_string_list(items, index);
			tau_err_set(err, TAU_ERR_INVALID, "mcp", "array entries must be strings");
			return TAU_ERR_INVALID;
		}
		items[index] = mcp_dup_cstr(yyjson_get_str(item), err);
		if (items[index] == NULL) {
			free_string_list(items, index);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		index++;
	}
	*out = items;
	*out_len = count;
	return TAU_OK;
}

static int parse_string_map(yyjson_val *value, char ***keys, char ***vals, size_t *out_len,
							tau_err *err) {
	yyjson_obj_iter iter;
	yyjson_val *key;
	char **key_list;
	char **value_list;
	size_t count;
	size_t index = 0;

	*keys = NULL;
	*vals = NULL;
	*out_len = 0;
	if (!yyjson_is_obj(value)) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "expected an object of string values");
		return TAU_ERR_INVALID;
	}
	count = yyjson_obj_size(value);
	if (count == 0) {
		return TAU_OK;
	}
	key_list = (char **)calloc(count, sizeof(*key_list));
	value_list = (char **)calloc(count, sizeof(*value_list));
	if (key_list == NULL || value_list == NULL) {
		free(key_list);
		free(value_list);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory reading object");
		return TAU_ERR_NOMEM;
	}
	yyjson_obj_iter_init(value, &iter);
	while ((key = yyjson_obj_iter_next(&iter)) != NULL) {
		yyjson_val *item = yyjson_obj_iter_get_val(key);
		const char *key_text = yyjson_get_str(key);

		if (!yyjson_is_str(item)) {
			free_string_list(key_list, index);
			free_string_list(value_list, index);
			tau_err_set(err, TAU_ERR_INVALID, "mcp", "object values must be strings");
			return TAU_ERR_INVALID;
		}
		key_list[index] = mcp_dup_cstr(key_text, err);
		value_list[index] = mcp_dup_cstr(yyjson_get_str(item), err);
		if (key_list[index] == NULL || value_list[index] == NULL) {
			free(key_list[index]);
			free(value_list[index]);
			free_string_list(key_list, index);
			free_string_list(value_list, index);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		index++;
	}
	*keys = key_list;
	*vals = value_list;
	*out_len = count;
	return TAU_OK;
}

static int parse_exposure_value(const char *text, tau_mcp_exposure *out) {
	if (text == NULL) {
		return 0;
	}
	if (strcmp(text, "direct") == 0) {
		*out = TAU_MCP_EXPOSURE_DIRECT;
	} else if (strcmp(text, "deferred") == 0) {
		*out = TAU_MCP_EXPOSURE_DEFERRED;
	} else if (strcmp(text, "codemode") == 0 ||
			   strcmp(text, "codemode-deferred") == 0) {
		*out = TAU_MCP_EXPOSURE_CODEMODE;
	} else if (strcmp(text, "hidden") == 0) {
		*out = TAU_MCP_EXPOSURE_HIDDEN;
	} else {
		return 0;
	}
	return 1;
}

static int parse_server_entry(yyjson_val *value, const char *name, tau_mcp_config *config,
							  tau_err *err) {
	yyjson_val *item;
	const char *text;
	int rc;

	memset(config, 0, sizeof(*config));
	config->enabled = true;
	config->exposure = TAU_MCP_EXPOSURE_DIRECT;
	config->timeout_ms = TAU_MCP_DEFAULT_TIMEOUT_MS;
	config->name = mcp_dup_cstr(name, err);
	if (config->name == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (!yyjson_is_obj(value)) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "server \"%s\" must be an object", name);
		config_free(config);
		return TAU_ERR_INVALID;
	}

	item = json_obj_get(value, "type");
	if (item != NULL) {
		if (!yyjson_is_str(item)) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp", "server \"%s\": type must be a string",
						name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
		text = yyjson_get_str(item);
		if (strcmp(text, "sse") == 0) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": legacy SSE transport is not supported", name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
		if (strcmp(text, "stdio") == 0) {
			config->has_type = true;
			config->type_is_http = false;
		} else if (strcmp(text, "http") == 0 || strcmp(text, "streamable-http") == 0) {
			config->has_type = true;
			config->type_is_http = true;
		} else {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": type must be stdio or http", name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
	}

	item = json_obj_get(value, "command");
	if (item != NULL) {
		if (!yyjson_is_str(item) || yyjson_get_str(item)[0] == '\0') {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": command must be a non-empty string", name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
		config->command = mcp_dup_cstr(yyjson_get_str(item), err);
		if (config->command == NULL) {
			config_free(config);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		config->has_command = true;
	}

	item = json_obj_get(value, "url");
	if (item != NULL) {
		if (!yyjson_is_str(item)) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp", "server \"%s\": url must be a string",
						name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
		text = yyjson_get_str(item);
		if (strncmp(text, "http://", 7) != 0 && strncmp(text, "https://", 8) != 0) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": url must use http or https", name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
		config->url = mcp_dup_cstr(text, err);
		if (config->url == NULL) {
			config_free(config);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		config->has_url = true;
	}

	item = json_obj_get(value, "args");
	if (item != NULL) {
		rc = parse_string_array(item, &config->args, &config->arg_count, err);
		if (rc != TAU_OK) {
			config_free(config);
			return rc;
		}
		config->has_args = true;
	}

	item = json_obj_get(value, "env");
	if (item != NULL) {
		size_t i;

		rc = parse_string_map(item, &config->env_keys, &config->env_vals,
							  &config->env_count, err);
		if (rc != TAU_OK) {
			config_free(config);
			return rc;
		}
		for (i = 0; i < config->env_count; i++) {
			if (config->env_keys[i][0] == '\0' || strchr(config->env_keys[i], '=') != NULL) {
				tau_err_set(err, TAU_ERR_INVALID, "mcp",
							"server \"%s\": invalid environment variable name", name);
				config_free(config);
				return TAU_ERR_INVALID;
			}
		}
		config->has_env = true;
	}

	item = json_obj_get(value, "cwd");
	if (item != NULL) {
		if (!yyjson_is_str(item)) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp", "server \"%s\": cwd must be a string",
						name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
		config->cwd = mcp_dup_cstr(yyjson_get_str(item), err);
		if (config->cwd == NULL) {
			config_free(config);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		config->has_cwd = true;
	}

	item = json_obj_get(value, "headers");
	if (item != NULL) {
		size_t i;

		rc = parse_string_map(item, &config->header_keys, &config->header_vals,
							  &config->header_count, err);
		if (rc != TAU_OK) {
			config_free(config);
			return rc;
		}
		for (i = 0; i < config->header_count; i++) {
			if (config->header_keys[i][0] == '\0' ||
				strchr(config->header_keys[i], ':') != NULL ||
				strchr(config->header_keys[i], '\r') != NULL ||
				strchr(config->header_keys[i], '\n') != NULL ||
				strchr(config->header_vals[i], '\r') != NULL ||
				strchr(config->header_vals[i], '\n') != NULL) {
				tau_err_set(err, TAU_ERR_INVALID, "mcp",
							"server \"%s\": invalid header name or value", name);
				config_free(config);
				return TAU_ERR_INVALID;
			}
		}
		config->has_headers = true;
	}

	item = json_obj_get(value, "enabled");
	if (item != NULL) {
		if (!yyjson_is_bool(item)) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": enabled must be a boolean", name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
		config->enabled = yyjson_get_bool(item);
		config->has_enabled = true;
	}

	item = json_obj_get(value, "exposure");
	if (item != NULL) {
		if (!yyjson_is_str(item) ||
			!parse_exposure_value(yyjson_get_str(item), &config->exposure)) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": invalid exposure", name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
		config->has_exposure = true;
	}

	item = json_obj_get(value, "timeout");
	if (item != NULL) {
		double seconds;

		if (!yyjson_is_num(item)) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": timeout must be a positive number", name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
		seconds = yyjson_get_num(item);
		if (!(seconds > 0.0) || seconds > TAU_MCP_MAX_TIMEOUT_SECONDS) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": timeout must be a positive number", name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
		config->timeout_ms = (unsigned)(seconds * 1000.0);
		if (config->timeout_ms == 0) {
			config->timeout_ms = 1;
		}
		config->has_timeout = true;
	}

	item = json_obj_get(value, "description");
	if (item != NULL) {
		if (!yyjson_is_str(item)) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": description must be a string", name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
		config->description = mcp_dup_cstr(yyjson_get_str(item), err);
		if (config->description == NULL) {
			config_free(config);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		config->has_description = true;
	}

	item = json_obj_get(value, "toolExposure");
	if (item != NULL) {
		yyjson_obj_iter iter;
		yyjson_val *key;
		size_t count;

		if (!yyjson_is_obj(item)) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": toolExposure must be an object", name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
		count = yyjson_obj_size(item);
		if (count != 0) {
			config->overrides = (tau_mcp_exposure_override *)calloc(
				count, sizeof(*config->overrides));
			if (config->overrides == NULL) {
				config_free(config);
				tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory reading toolExposure");
				return TAU_ERR_NOMEM;
			}
			yyjson_obj_iter_init(item, &iter);
			while ((key = yyjson_obj_iter_next(&iter)) != NULL) {
				yyjson_val *entry = yyjson_obj_iter_get_val(key);
				tau_mcp_exposure exposure;

				if (!yyjson_is_str(entry) ||
					!parse_exposure_value(yyjson_get_str(entry), &exposure)) {
					tau_err_set(err, TAU_ERR_INVALID, "mcp",
								"server \"%s\": invalid toolExposure value", name);
					config_free(config);
					return TAU_ERR_INVALID;
				}
				config->overrides[config->override_count].pattern =
					mcp_dup_cstr(yyjson_get_str(key), err);
				if (config->overrides[config->override_count].pattern == NULL) {
					config_free(config);
					return err != NULL ? err->code : TAU_ERR_NOMEM;
				}
				config->overrides[config->override_count].exposure = exposure;
				config->override_count++;
			}
		}
		config->has_tool_exposure = true;
	}

	return TAU_OK;
}

static int config_validate(tau_mcp_config *config, tau_err *err) {
	if (!valid_server_name(config->name)) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "invalid MCP server name \"%s\"",
					config->name != NULL ? config->name : "");
		return TAU_ERR_INVALID;
	}
	if (config->has_type) {
		if (config->type_is_http && !config->has_url) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": http transport requires url", config->name);
			return TAU_ERR_INVALID;
		}
		if (!config->type_is_http && !config->has_command) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": stdio transport requires command", config->name);
			return TAU_ERR_INVALID;
		}
	} else if (!config->has_url && !config->has_command) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp",
					"server \"%s\" needs either command (stdio) or url (streamable HTTP)",
					config->name);
		return TAU_ERR_INVALID;
	}
	return TAU_OK;
}

static void config_merge(tau_mcp_config *base, tau_mcp_config *override) {
	if (override->has_type) {
		base->has_type = true;
		base->type_is_http = override->type_is_http;
	}
	if (override->has_command) {
		free(base->command);
		base->command = override->command;
		override->command = NULL;
		base->has_command = true;
	}
	if (override->has_url) {
		free(base->url);
		base->url = override->url;
		override->url = NULL;
		base->has_url = true;
	}
	if (override->has_args) {
		free_string_list(base->args, base->arg_count);
		base->args = override->args;
		base->arg_count = override->arg_count;
		override->args = NULL;
		override->arg_count = 0;
		base->has_args = true;
	}
	if (override->has_env) {
		free_string_list(base->env_keys, base->env_count);
		free_string_list(base->env_vals, base->env_count);
		base->env_keys = override->env_keys;
		base->env_vals = override->env_vals;
		base->env_count = override->env_count;
		override->env_keys = NULL;
		override->env_vals = NULL;
		override->env_count = 0;
		base->has_env = true;
	}
	if (override->has_cwd) {
		free(base->cwd);
		base->cwd = override->cwd;
		override->cwd = NULL;
		base->has_cwd = true;
	}
	if (override->has_headers) {
		free_string_list(base->header_keys, base->header_count);
		free_string_list(base->header_vals, base->header_count);
		base->header_keys = override->header_keys;
		base->header_vals = override->header_vals;
		base->header_count = override->header_count;
		override->header_keys = NULL;
		override->header_vals = NULL;
		override->header_count = 0;
		base->has_headers = true;
	}
	if (override->has_enabled) {
		base->enabled = override->enabled;
		base->has_enabled = true;
	}
	if (override->has_exposure) {
		base->exposure = override->exposure;
		base->has_exposure = true;
	}
	if (override->has_timeout) {
		base->timeout_ms = override->timeout_ms;
		base->has_timeout = true;
	}
	if (override->has_description) {
		free(base->description);
		base->description = override->description;
		override->description = NULL;
		base->has_description = true;
	}
	if (override->has_tool_exposure) {
		size_t i;

		for (i = 0; i < base->override_count; i++) {
			free(base->overrides[i].pattern);
		}
		free(base->overrides);
		base->overrides = override->overrides;
		base->override_count = override->override_count;
		override->overrides = NULL;
		override->override_count = 0;
		base->has_tool_exposure = true;
	}
}

static bool config_tool_hidden(const tau_mcp_config *config, const char *tool_name) {
	size_t i;
	tau_mcp_exposure exposure = config->exposure;

	for (i = 0; i < config->override_count; i++) {
		if (strcmp(config->overrides[i].pattern, tool_name) == 0) {
			exposure = config->overrides[i].exposure;
			return exposure == TAU_MCP_EXPOSURE_HIDDEN;
		}
	}
	for (i = 0; i < config->override_count; i++) {
		const char *pattern = config->overrides[i].pattern;
		const char *star = strchr(pattern, '*');

		if (star != NULL) {
			size_t prefix = (size_t)(star - pattern);
			size_t suffix_len = strlen(star + 1);
			size_t name_len = strlen(tool_name);

			if (name_len >= prefix + suffix_len &&
				strncmp(tool_name, pattern, prefix) == 0 &&
				strcmp(tool_name + name_len - suffix_len, star + 1) == 0) {
				exposure = config->overrides[i].exposure;
				return exposure == TAU_MCP_EXPOSURE_HIDDEN;
			}
		}
	}
	return exposure == TAU_MCP_EXPOSURE_HIDDEN;
}

static tau_mcp_server *find_server(tau_mcp_manager *manager, const char *name) {
	size_t i;

	for (i = 0; i < manager->server_count; i++) {
		if (strcmp(manager->servers[i]->config.name, name) == 0) {
			return manager->servers[i];
		}
	}
	return NULL;
}

static void manager_warnf(tau_mcp_manager *manager, const char *fmt, ...) {
	char message[768];
	va_list args;

	if (manager == NULL || manager->warn == NULL) {
		return;
	}
	va_start(args, fmt);
	(void)vsnprintf(message, sizeof(message), fmt, args);
	va_end(args);
	manager->warn(message, manager->warn_ctx);
}

static int manager_add_server(tau_mcp_manager *manager, tau_mcp_config *config, tau_err *err) {
	tau_mcp_server *existing;
	tau_mcp_server *server;
	size_t i;

	existing = find_server(manager, config->name);
	if (existing != NULL) {
		config_merge(&existing->config, config);
		config_free(config);
		return config_validate(&existing->config, err);
	}
	for (i = 0; i < manager->server_count; i++) {
		if (namespace_conflicts(manager->servers[i]->config.name, config->name)) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server names \"%s\" and \"%s\" share the same tool namespace",
						manager->servers[i]->config.name, config->name);
			config_free(config);
			return TAU_ERR_INVALID;
		}
	}
	if (config_validate(config, err) != TAU_OK) {
		config_free(config);
		return err != NULL ? err->code : TAU_ERR_INVALID;
	}
	if (manager->server_count == manager->server_cap) {
		size_t cap = manager->server_cap == 0 ? 4 : manager->server_cap * 2;
		tau_mcp_server **grown;

		if (cap < manager->server_cap ||
			cap > ((size_t)-1) / sizeof(*grown)) {
			config_free(config);
			tau_err_set(err, TAU_ERR_NOMEM, "mcp", "too many MCP servers");
			return TAU_ERR_NOMEM;
		}
		grown = (tau_mcp_server **)realloc(manager->servers, cap * sizeof(*grown));
		if (grown == NULL) {
			config_free(config);
			tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory adding MCP server");
			return TAU_ERR_NOMEM;
		}
		manager->servers = grown;
		manager->server_cap = cap;
	}
	server = (tau_mcp_server *)calloc(1, sizeof(*server));
	if (server == NULL) {
		config_free(config);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory adding MCP server");
		return TAU_ERR_NOMEM;
	}
	server->config = *config;
	memset(config, 0, sizeof(*config));
	server->pid = -1;
	server->stdin_fd = -1;
	server->stdout_fd = -1;
	tau_buf_init(&server->stdout_buf);
	manager->servers[manager->server_count++] = server;
	return TAU_OK;
}

static int manager_new(const char *cwd, tau_mcp_warn_fn warn, void *warn_ctx,
					   tau_mcp_manager **out, tau_err *err) {
	tau_mcp_manager *manager;

	*out = NULL;
	manager = (tau_mcp_manager *)calloc(1, sizeof(*manager));
	if (manager == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory creating MCP manager");
		return TAU_ERR_NOMEM;
	}
	manager->cwd = mcp_dup_cstr(cwd, err);
	if (manager->cwd == NULL) {
		free(manager);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	manager->next_id = 1;
	manager->warn = warn;
	manager->warn_ctx = warn_ctx;
	*out = manager;
	return TAU_OK;
}

static void strip_bom(tau_buf *buf) {
	if (buf->len >= 3 && buf->data[0] == 0xEF && buf->data[1] == 0xBB &&
		buf->data[2] == 0xBF) {
		memmove(buf->data, buf->data + 3, buf->len - 3);
		buf->len -= 3;
	}
}

static int manager_load_file_into(tau_mcp_manager *manager, const char *path, bool required,
								  tau_err *err) {
	tau_buf buf;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	yyjson_val *servers;
	yyjson_obj_iter iter;
	yyjson_val *key;
	int rc;

	if (!tau_fs_exists(path)) {
		if (required) {
			tau_err_set(err, TAU_ERR_IO, "mcp", "MCP config not found: %s", path);
			return TAU_ERR_IO;
		}
		return TAU_OK;
	}
	if (tau_fs_is_dir(path)) {
		tau_err_set(err, TAU_ERR_IO, "mcp", "MCP config is a directory: %s", path);
		return TAU_ERR_IO;
	}
	tau_buf_init(&buf);
	rc = tau_fs_read_file(path, &buf, err);
	if (rc != TAU_OK) {
		tau_buf_free(&buf);
		return rc;
	}
	strip_bom(&buf);
	doc = yyjson_read_opts((char *)buf.data, buf.len, YYJSON_READ_NOFLAG, NULL, NULL);
	tau_buf_free(&buf);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "mcp", "invalid JSON in %s", path);
		return TAU_ERR_JSON;
	}
	root = yyjson_doc_get_root(doc);
	if (root == NULL || !yyjson_is_obj(root)) {
		yyjson_doc_free(doc);
		tau_err_set(err, TAU_ERR_JSON, "mcp", "MCP config %s must be an object", path);
		return TAU_ERR_JSON;
	}
	servers = yyjson_obj_get(root, "mcpServers");
	if (servers == NULL) {
		yyjson_doc_free(doc);
		return TAU_OK;
	}
	if (!yyjson_is_obj(servers)) {
		yyjson_doc_free(doc);
		tau_err_set(err, TAU_ERR_JSON, "mcp",
					"MCP config %s: mcpServers must be an object", path);
		return TAU_ERR_JSON;
	}
	yyjson_obj_iter_init(servers, &iter);
	while ((key = yyjson_obj_iter_next(&iter)) != NULL) {
		yyjson_val *value = yyjson_obj_iter_get_val(key);
		const char *name = yyjson_get_str(key);
		tau_mcp_config config;

		rc = parse_server_entry(value, name, &config, err);
		if (rc != TAU_OK) {
			yyjson_doc_free(doc);
			return rc;
		}
		rc = manager_add_server(manager, &config, err);
		if (rc != TAU_OK) {
			config_free(&config);
			yyjson_doc_free(doc);
			return rc;
		}
	}
	yyjson_doc_free(doc);
	return TAU_OK;
}

static int manager_load_path_optional(tau_mcp_manager *manager, const char *cwd,
									  const char *path, bool required, tau_err *err) {
	tau_str joined;
	int rc = TAU_OK;

	tau_str_init(&joined);
	if (tau_path_is_absolute(path)) {
		rc = tau_str_set(&joined, path, strlen(path), err);
	} else {
		rc = tau_path_join(&joined, cwd, path, err);
	}
	if (rc == TAU_OK) {
		rc = manager_load_file_into(manager, joined.data, required, err);
	}
	tau_str_free(&joined);
	return rc;
}

static int expand_home(const char *value, tau_str *out, tau_err *err) {
	return tau_path_expand_tilde(value, out, err);
}

static int resolve_config_value(const char *value, const char *cwd, tau_str *out,
								tau_err *err) {
	size_t i;
	size_t len;

	if (value == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "null config value");
		return TAU_ERR_INVALID;
	}
	len = strlen(value);
	if (value[0] == '!') {
		FILE *pipe;
		char chunk[4096];

		pipe = popen(value + 1, "r");
		if (pipe == NULL) {
			tau_err_set_errno(err, "mcp", "popen");
			return TAU_ERR_IO;
		}
		for (;;) {
			size_t n = fread(chunk, 1, sizeof(chunk), pipe);

			if (n != 0) {
				if (tau_str_append(out, chunk, n, err) != TAU_OK) {
					(void)pclose(pipe);
					return err != NULL ? err->code : TAU_ERR_NOMEM;
				}
			}
			if (n < sizeof(chunk)) {
				if (ferror(pipe)) {
					(void)pclose(pipe);
					tau_err_set(err, TAU_ERR_IO, "mcp", "failed to read config command output");
					return TAU_ERR_IO;
				}
				break;
			}
		}
		if (pclose(pipe) != 0) {
			tau_err_set(err, TAU_ERR_IO, "mcp", "config command failed: %s", value + 1);
			return TAU_ERR_IO;
		}
		while (out->len != 0 &&
			   (out->data[out->len - 1] == '\n' || out->data[out->len - 1] == '\r' ||
				out->data[out->len - 1] == ' ' || out->data[out->len - 1] == '\t')) {
			out->data[--out->len] = '\0';
		}
		if (out->len == 0) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"config command produced no output: %s", value + 1);
			return TAU_ERR_INVALID;
		}
		return TAU_OK;
	}
	for (i = 0; i < len; i++) {
		if (value[i] != '$') {
			if (tau_str_append(out, value + i, 1, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			continue;
		}
		if (i + 1 < len && value[i + 1] == '$') {
			if (tau_str_append(out, "$", 1, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			i++;
			continue;
		}
		if (i + 1 < len && value[i + 1] == '!') {
			if (tau_str_append(out, "!", 1, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			i++;
			continue;
		}
		if (i + 1 < len && value[i + 1] == '{') {
			const char *end = strchr(value + i + 2, '}');
			char name[256];
			const char *env;
			size_t name_len;

			if (end == NULL) {
				tau_err_set(err, TAU_ERR_INVALID, "mcp", "unterminated environment reference");
				return TAU_ERR_INVALID;
			}
			name_len = (size_t)(end - (value + i + 2));
			if (name_len == 0 || name_len >= sizeof(name)) {
				tau_err_set(err, TAU_ERR_INVALID, "mcp", "invalid environment reference");
				return TAU_ERR_INVALID;
			}
			memcpy(name, value + i + 2, name_len);
			name[name_len] = '\0';
			env = getenv(name);
			if (env == NULL) {
				tau_err_set(err, TAU_ERR_INVALID, "mcp",
							"environment variable %s is not set", name);
				return TAU_ERR_INVALID;
			}
			if (tau_str_append_cstr(out, env, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			i = (size_t)(end - value);
			continue;
		}
		{
			size_t start = i + 1;
			size_t end = start;

			while (end < len &&
				   ((value[end] >= 'A' && value[end] <= 'Z') ||
					(value[end] >= 'a' && value[end] <= 'z') ||
					(value[end] >= '0' && value[end] <= '9') || value[end] == '_')) {
				end++;
			}
			if (end == start) {
				if (tau_str_append(out, "$", 1, err) != TAU_OK) {
					return err != NULL ? err->code : TAU_ERR_NOMEM;
				}
				continue;
			}
			{
				char name[256];
				const char *env;
				size_t name_len = end - start;

				if (name_len >= sizeof(name)) {
					tau_err_set(err, TAU_ERR_INVALID, "mcp", "environment name too long");
					return TAU_ERR_INVALID;
				}
				memcpy(name, value + start, name_len);
				name[name_len] = '\0';
				env = getenv(name);
				if (env == NULL) {
					tau_err_set(err, TAU_ERR_INVALID, "mcp",
								"environment variable %s is not set", name);
					return TAU_ERR_INVALID;
				}
				if (tau_str_append_cstr(out, env, err) != TAU_OK) {
					return err != NULL ? err->code : TAU_ERR_NOMEM;
				}
			}
			i = end - 1;
		}
	}
	(void)cwd;
	return TAU_OK;
}

static int resolve_stdio_env(tau_mcp_server *server, tau_str **keys, tau_str **vals,
							 tau_err *err) {
	size_t count = server->config.env_count;
	tau_str *key_list = NULL;
	tau_str *value_list = NULL;
	size_t i;
	int rc = TAU_OK;

	if (count == 0) {
		*keys = NULL;
		*vals = NULL;
		return TAU_OK;
	}
	key_list = (tau_str *)calloc(count, sizeof(*key_list));
	value_list = (tau_str *)calloc(count, sizeof(*value_list));
	if (key_list == NULL || value_list == NULL) {
		free(key_list);
		free(value_list);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory resolving environment");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < count; i++) {
		tau_str_init(&key_list[i]);
		tau_str_init(&value_list[i]);
	}
	for (i = 0; i < count && rc == TAU_OK; i++) {
		rc = tau_str_append_cstr(&key_list[i], server->config.env_keys[i], err);
		if (rc == TAU_OK) {
			rc = resolve_config_value(server->config.env_vals[i], NULL, &value_list[i], err);
		}
	}
	if (rc != TAU_OK) {
		for (i = 0; i < count; i++) {
			tau_str_free(&key_list[i]);
			tau_str_free(&value_list[i]);
		}
		free(key_list);
		free(value_list);
		return rc;
	}
	*keys = key_list;
	*vals = value_list;
	return TAU_OK;
}

static void free_tau_str_list(tau_str *items, size_t count) {
	size_t i;

	for (i = 0; i < count; i++) {
		tau_str_free(&items[i]);
	}
	free(items);
}

static int resolve_http_headers(tau_mcp_server *server, tau_err *err) {
	size_t count = server->config.header_count;
	size_t i;
	int rc = TAU_OK;

	free_string_list(server->http_headers, server->http_header_count);
	server->http_headers = NULL;
	server->http_header_count = 0;
	if (count == 0) {
		return TAU_OK;
	}
	server->http_headers = (char **)calloc(count, sizeof(*server->http_headers));
	if (server->http_headers == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory resolving headers");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < count && rc == TAU_OK; i++) {
		tau_str value;
		tau_str header;

		tau_str_init(&value);
		tau_str_init(&header);
		rc = resolve_config_value(server->config.header_vals[i], NULL, &value, err);
		if (rc == TAU_OK &&
			(value.data != NULL &&
			 (strchr(value.data, '\r') != NULL || strchr(value.data, '\n') != NULL))) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"server \"%s\": header value contains a newline",
						server->config.name);
			rc = TAU_ERR_INVALID;
		}
		if (rc == TAU_OK) {
			rc = tau_str_appendf(&header, err, "%s: %s", server->config.header_keys[i],
								 value.data != NULL ? value.data : "");
		}
		if (rc == TAU_OK) {
			server->http_headers[i] = mcp_dup_n(header.data, header.len, err);
			if (server->http_headers[i] == NULL) {
				rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			} else {
				server->http_header_count++;
			}
		}
		tau_str_free(&header);
		tau_str_free(&value);
	}
	if (rc != TAU_OK) {
		free_string_list(server->http_headers, server->http_header_count);
		server->http_headers = NULL;
		server->http_header_count = 0;
	}
	return rc;
}

static void server_close(tau_mcp_server *server) {
	if (server == NULL) {
		return;
	}
	if (server->stdin_fd >= 0) {
		(void)close(server->stdin_fd);
		server->stdin_fd = -1;
	}
	if (server->pid > 0) {
		struct timespec delay;
		int status = 0;
		bool exited = false;
		int i;

		delay.tv_sec = 0;
		delay.tv_nsec = 10 * 1000 * 1000;
		for (i = 0; i < 50; i++) {
			pid_t waited = waitpid(server->pid, &status, WNOHANG);

			if (waited == server->pid || (waited < 0 && errno == ECHILD)) {
				exited = true;
				break;
			}
			if (waited < 0 && errno != EINTR) {
				break;
			}
			(void)nanosleep(&delay, NULL);
		}
		if (!exited) {
			if (kill(-server->pid, SIGTERM) != 0) {
				(void)kill(server->pid, SIGTERM);
			}
			for (i = 0; i < 200; i++) {
				pid_t waited = waitpid(server->pid, &status, WNOHANG);

				if (waited == server->pid || (waited < 0 && errno == ECHILD)) {
					exited = true;
					break;
				}
				if (waited < 0 && errno != EINTR) {
					break;
				}
				delay.tv_nsec = 10 * 1000 * 1000;
				(void)nanosleep(&delay, NULL);
			}
		}
		if (!exited) {
			if (kill(-server->pid, SIGKILL) != 0) {
				(void)kill(server->pid, SIGKILL);
			}
			(void)waitpid(server->pid, &status, 0);
		}
		server->pid = -1;
	}
	if (server->stdout_fd >= 0) {
		(void)close(server->stdout_fd);
		server->stdout_fd = -1;
	}
	tau_buf_free(&server->stdout_buf);
	tau_buf_init(&server->stdout_buf);
	server->eof = false;
	free(server->session_id);
	server->session_id = NULL;
	free(server->protocol_version);
	server->protocol_version = NULL;
	free_string_list(server->http_headers, server->http_header_count);
	server->http_headers = NULL;
	server->http_header_count = 0;
}

static void server_free(tau_mcp_server *server) {
	if (server == NULL) {
		return;
	}
	server_close(server);
	config_free(&server->config);
	free(server);
}

static int read_some(tau_mcp_server *server, tau_err *err) {
	unsigned char chunk[65536];

	for (;;) {
		ssize_t n = read(server->stdout_fd, chunk, sizeof(chunk));

		if (n > 0) {
			if (server->stdout_buf.len + (size_t)n > TAU_MCP_MAX_MESSAGE_BYTES) {
				tau_err_set(err, TAU_ERR_NOMEM, "mcp",
							"MCP stdio message exceeds %u bytes",
							(unsigned)TAU_MCP_MAX_MESSAGE_BYTES);
				return TAU_ERR_NOMEM;
			}
			if (tau_buf_append(&server->stdout_buf, chunk, (size_t)n, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			continue;
		}
		if (n == 0) {
			server->eof = true;
			return TAU_OK;
		}
		if (errno == EINTR) {
			continue;
		}
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			return TAU_OK;
		}
		tau_err_set_errno(err, "mcp", "read MCP stdio");
		return TAU_ERR_IO;
	}
}

static int write_all(tau_mcp_server *server, const char *data, size_t len,
					 uint64_t deadline, tau_err *err) {
	size_t offset = 0;

	while (offset < len) {
		struct pollfd fds[2];
		uint64_t now = tau_now_ms();
		uint64_t remaining;
		int timeout;
		int ready;

		if (now >= deadline) {
			tau_err_set(err, TAU_ERR_TIMEOUT, "mcp", "MCP stdio write timed out");
			return TAU_ERR_TIMEOUT;
		}
		remaining = deadline - now;
		timeout = remaining > 2147483647u ? 2147483647 : (int)remaining;
		fds[0].fd = server->stdin_fd;
		fds[0].events = POLLOUT;
		fds[0].revents = 0;
		fds[1].fd = server->stdout_fd;
		fds[1].events = POLLIN;
		fds[1].revents = 0;
		ready = poll(fds, 2, timeout);
		if (ready < 0) {
			if (errno == EINTR) {
				continue;
			}
			tau_err_set_errno(err, "mcp", "poll MCP stdio");
			return TAU_ERR_IO;
		}
		if (ready == 0) {
			continue;
		}
		if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
			int rc = read_some(server, err);

			if (rc != TAU_OK) {
				return rc;
			}
		}
		if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
			tau_err_set(err, TAU_ERR_IO, "mcp", "MCP stdio server closed its input");
			return TAU_ERR_IO;
		}
		if (fds[0].revents & POLLOUT) {
			ssize_t n = write(server->stdin_fd, data + offset, len - offset);

			if (n > 0) {
				offset += (size_t)n;
				continue;
			}
			if (n < 0 && errno == EINTR) {
				continue;
			}
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
				continue;
			}
			tau_err_set_errno(err, "mcp", "write MCP stdio");
			return TAU_ERR_IO;
		}
	}
	return TAU_OK;
}

static int next_line(tau_mcp_server *server, tau_str *line, tau_err *err) {
	size_t i;

	for (i = 0; i < server->stdout_buf.len; i++) {
		if (server->stdout_buf.data[i] == '\n') {
			size_t len = i;

			if (len != 0 && server->stdout_buf.data[len - 1] == '\r') {
				len--;
			}
			tau_str_clear(line);
			if (tau_str_append(line, (const char *)server->stdout_buf.data, len, err) !=
				TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			tau_buf_consume(&server->stdout_buf, i + 1);
			return TAU_OK;
		}
	}
	if (server->stdout_buf.len > TAU_MCP_MAX_MESSAGE_BYTES) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "MCP stdio message is too large");
		return TAU_ERR_NOMEM;
	}
	return TAU_ERR_AGAIN;
}

static int wait_line(tau_mcp_server *server, uint64_t deadline, tau_str *line,
					 tau_err *err) {
	for (;;) {
		uint64_t now = tau_now_ms();
		uint64_t remaining;
		struct pollfd pfd;
		int ready;
		int rc;

		rc = next_line(server, line, err);
		if (rc == TAU_OK) {
			return TAU_OK;
		}
		if (rc != TAU_ERR_AGAIN) {
			return rc;
		}
		if (server->eof) {
			tau_err_set(err, TAU_ERR_IO, "mcp", "MCP stdio server closed its output");
			return TAU_ERR_IO;
		}
		if (now >= deadline) {
			tau_err_set(err, TAU_ERR_TIMEOUT, "mcp", "MCP stdio request timed out");
			return TAU_ERR_TIMEOUT;
		}
		remaining = deadline - now;
		pfd.fd = server->stdout_fd;
		pfd.events = POLLIN;
		pfd.revents = 0;
		ready = poll(&pfd, 1, remaining > 2147483647u ? 2147483647 : (int)remaining);
		if (ready < 0) {
			if (errno == EINTR) {
				continue;
			}
			tau_err_set_errno(err, "mcp", "poll MCP stdio");
			return TAU_ERR_IO;
		}
		if (ready == 0) {
			continue;
		}
		rc = read_some(server, err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
}

extern char **environ;

static bool env_entry_matches(const char *entry, const char *key, size_t key_len) {
	return strncmp(entry, key, key_len) == 0 && entry[key_len] == '=';
}

static int build_envp(const tau_mcp_server *server, const tau_str *env_keys,
					  const tau_str *env_vals, char ***out, tau_err *err) {
	size_t base_count = 0;
	size_t override_count = server->config.env_count;
	size_t i;
	size_t write = 0;
	char **envp;

	*out = NULL;
	while (environ != NULL && environ[base_count] != NULL) {
		base_count++;
	}
	if (base_count > ((size_t)-1) - override_count - 1) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "environment is too large");
		return TAU_ERR_NOMEM;
	}
	envp = (char **)calloc(base_count + override_count + 1, sizeof(*envp));
	if (envp == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory copying environment");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < base_count; i++) {
		size_t j;
		bool replaced = false;

		for (j = 0; j < override_count; j++) {
			if (env_entry_matches(environ[i], env_keys[j].data, env_keys[j].len)) {
				replaced = true;
				break;
			}
		}
		if (replaced) {
			continue;
		}
		envp[write] = mcp_dup_cstr(environ[i], err);
		if (envp[write] == NULL) {
			free_string_list(envp, write);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		write++;
	}
	for (i = 0; i < override_count; i++) {
		tau_str entry;

		tau_str_init(&entry);
		if (tau_str_appendf(&entry, err, "%s=%s", env_keys[i].data,
							env_vals[i].data != NULL ? env_vals[i].data : "") != TAU_OK) {
			tau_str_free(&entry);
			free_string_list(envp, write);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		envp[write] = mcp_dup_n(entry.data, entry.len, err);
		tau_str_free(&entry);
		if (envp[write] == NULL) {
			free_string_list(envp, write);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		write++;
	}
	envp[write] = NULL;
	*out = envp;
	return TAU_OK;
}

static int stdio_start(tau_mcp_manager *manager, tau_mcp_server *server, tau_err *err) {
	int input_pipe[2] = {-1, -1};
	int output_pipe[2] = {-1, -1};
	pid_t pid;
	tau_str *env_keys = NULL;
	tau_str *env_vals = NULL;
	char **envp = NULL;
	tau_str cwd;
	tau_str command;
	char **argv = NULL;
	size_t arg_count = server->config.arg_count;
	size_t i;
	int rc;

	tau_str_init(&cwd);
	tau_str_init(&command);
	rc = resolve_stdio_env(server, &env_keys, &env_vals, err);
	if (rc != TAU_OK) {
		return rc;
	}
	rc = expand_home(server->config.command, &command, err);
	if (rc != TAU_OK) {
		goto done;
	}
	if (server->config.has_cwd && server->config.cwd[0] != '\0') {
		tau_str expanded;

		tau_str_init(&expanded);
		rc = expand_home(server->config.cwd, &expanded, err);
		if (rc == TAU_OK) {
			if (tau_path_is_absolute(expanded.data)) {
				rc = tau_str_set(&cwd, expanded.data, expanded.len, err);
			} else {
				rc = tau_path_join(&cwd, manager->cwd, expanded.data, err);
			}
		}
		tau_str_free(&expanded);
	} else {
		rc = tau_str_set(&cwd, manager->cwd, strlen(manager->cwd), err);
	}
	if (rc != TAU_OK) {
		goto done;
	}
	rc = build_envp(server, env_keys, env_vals, &envp, err);
	if (rc != TAU_OK) {
		goto done;
	}
	argv = (char **)calloc(arg_count + 2, sizeof(*argv));
	if (argv == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory building command");
		rc = TAU_ERR_NOMEM;
		goto done;
	}
	argv[0] = command.data;
	for (i = 0; i < arg_count; i++) {
		tau_str expanded;

		tau_str_init(&expanded);
		rc = expand_home(server->config.args[i], &expanded, err);
		if (rc != TAU_OK) {
			tau_str_free(&expanded);
			goto done;
		}
		argv[i + 1] = mcp_dup_n(expanded.data, expanded.len, err);
		tau_str_free(&expanded);
		if (argv[i + 1] == NULL) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			goto done;
		}
	}
	argv[arg_count + 1] = NULL;

	if (pipe(input_pipe) != 0) {
		tau_err_set_errno(err, "mcp", "pipe");
		rc = TAU_ERR_IO;
		goto done;
	}
	if (pipe(output_pipe) != 0) {
		tau_err_set_errno(err, "mcp", "pipe");
		(void)close(input_pipe[0]);
		(void)close(input_pipe[1]);
		input_pipe[0] = -1;
		input_pipe[1] = -1;
		rc = TAU_ERR_IO;
		goto done;
	}
	pid = fork();
	if (pid < 0) {
		tau_err_set_errno(err, "mcp", "fork");
		rc = TAU_ERR_IO;
		goto done;
	}
	if (pid == 0) {
		(void)setpgid(0, 0);
		if (dup2(input_pipe[0], STDIN_FILENO) < 0 ||
			dup2(output_pipe[1], STDOUT_FILENO) < 0) {
			_exit(127);
		}
		if (input_pipe[0] > STDERR_FILENO) {
			(void)close(input_pipe[0]);
		}
		if (input_pipe[1] > STDERR_FILENO) {
			(void)close(input_pipe[1]);
		}
		if (output_pipe[0] > STDERR_FILENO) {
			(void)close(output_pipe[0]);
		}
		if (output_pipe[1] > STDERR_FILENO) {
			(void)close(output_pipe[1]);
		}
		if (chdir(cwd.data != NULL ? cwd.data : ".") != 0) {
			_exit(127);
		}
		environ = envp;
		execvp(argv[0], argv);
		_exit(127);
	}
	(void)close(input_pipe[0]);
	input_pipe[0] = -1;
	(void)close(output_pipe[1]);
	output_pipe[1] = -1;
	(void)setpgid(pid, pid);
	server->pid = pid;
	server->stdin_fd = input_pipe[1];
	input_pipe[1] = -1;
	server->stdout_fd = output_pipe[0];
	output_pipe[0] = -1;
	{
		int flags = fcntl(server->stdin_fd, F_GETFL, 0);

		if (flags >= 0) {
			(void)fcntl(server->stdin_fd, F_SETFL, flags | O_NONBLOCK);
		}
		flags = fcntl(server->stdout_fd, F_GETFL, 0);
		if (flags >= 0) {
			(void)fcntl(server->stdout_fd, F_SETFL, flags | O_NONBLOCK);
		}
	}
	rc = TAU_OK;

done:
	if (input_pipe[0] >= 0) {
		(void)close(input_pipe[0]);
	}
	if (input_pipe[1] >= 0) {
		(void)close(input_pipe[1]);
	}
	if (output_pipe[0] >= 0) {
		(void)close(output_pipe[0]);
	}
	if (output_pipe[1] >= 0) {
		(void)close(output_pipe[1]);
	}
	if (argv != NULL) {
		for (i = 0; i < arg_count; i++) {
			free(argv[i + 1]);
		}
		free(argv);
	}
	if (envp != NULL) {
		size_t envp_count = 0;

		while (envp[envp_count] != NULL) {
			envp_count++;
		}
		free_string_list(envp, envp_count);
	}
	if (env_keys != NULL) {
		free_tau_str_list(env_keys, server->config.env_count);
	}
	if (env_vals != NULL) {
		free_tau_str_list(env_vals, server->config.env_count);
	}
	tau_str_free(&cwd);
	tau_str_free(&command);
	return rc;
}

static int stdio_exchange(tau_mcp_server *server, const char *body, size_t len, int id,
						  tau_mcp_response *response, tau_err *err) {
	uint64_t deadline = tau_now_ms() + server->config.timeout_ms;
	tau_str line;
	tau_err local_err;
	int rc;

	tau_str_init(&line);
	rc = write_all(server, body, len, deadline, err);
	if (rc != TAU_OK) {
		tau_str_free(&line);
		return rc;
	}
	{
		const char *newline = "\n";

		rc = write_all(server, newline, 1, deadline, err);
	}
	while (rc == TAU_OK) {
		yyjson_doc *doc;
		yyjson_val *root;
		yyjson_val *method;
		tau_err_clear(&local_err);
		rc = wait_line(server, deadline, &line, &local_err);
		if (rc != TAU_OK) {
			*err = local_err;
			break;
		}
		if (line.len == 0) {
			continue;
		}
		doc = yyjson_read_opts((char *)line.data, line.len, YYJSON_READ_NOFLAG, NULL, NULL);
		if (doc == NULL) {
			tau_err_set(err, TAU_ERR_JSON, "mcp", "invalid JSON-RPC message from MCP server");
			rc = TAU_ERR_JSON;
			break;
		}
		root = yyjson_doc_get_root(doc);
		if (root == NULL || !yyjson_is_obj(root)) {
			yyjson_doc_free(doc);
			tau_err_set(err, TAU_ERR_JSON, "mcp", "MCP server sent a non-object message");
			rc = TAU_ERR_JSON;
			break;
		}
		method = yyjson_obj_get(root, "method");
		if (method != NULL) {
			yyjson_val *request_id = yyjson_obj_get(root, "id");

			if (request_id != NULL && !yyjson_is_null(request_id)) {
				tau_str reply;
				yyjson_mut_doc *reply_doc = yyjson_mut_doc_new(NULL);
				yyjson_mut_val *reply_root = NULL;

				tau_str_init(&reply);
				if (reply_doc != NULL) {
					reply_root = yyjson_mut_obj(reply_doc);
					if (reply_root != NULL) {
						(void)yyjson_mut_obj_add_strcpy(reply_doc, reply_root, "jsonrpc", "2.0");
						(void)yyjson_mut_obj_add_val(reply_doc, reply_root, "id",
													 yyjson_val_mut_copy(reply_doc, request_id));
						if (yyjson_is_str(method) &&
							strcmp(yyjson_get_str(method), "ping") == 0) {
							(void)yyjson_mut_obj_add_val(reply_doc, reply_root, "result",
														 yyjson_mut_obj(reply_doc));
						} else {
							yyjson_mut_val *error = yyjson_mut_obj(reply_doc);

							if (error != NULL) {
								(void)yyjson_mut_obj_add_int(reply_doc, error, "code", -32601);
								(void)yyjson_mut_obj_add_strcpy(reply_doc, error, "message",
																"Method not found");
								(void)yyjson_mut_obj_add_val(reply_doc, reply_root, "error", error);
							}
						}
						yyjson_mut_doc_set_root(reply_doc, reply_root);
						{
							char *text = yyjson_mut_write(reply_doc, YYJSON_WRITE_NOFLAG, NULL);

							if (text != NULL) {
								(void)tau_str_append_cstr(&reply, text, &local_err);
								free(text);
							}
						}
						if (reply.len != 0) {
							(void)tau_str_append_cstr(&reply, "\n", &local_err);
							(void)write_all(server, reply.data, reply.len, deadline, &local_err);
						}
					}
					yyjson_mut_doc_free(reply_doc);
				}
				tau_str_free(&reply);
			}
			yyjson_doc_free(doc);
			continue;
		}
		{
			yyjson_val *response_id = yyjson_obj_get(root, "id");

			if (response_id == NULL || !yyjson_is_int(response_id) ||
				yyjson_get_int(response_id) != id) {
				yyjson_doc_free(doc);
				continue;
			}
			if (yyjson_obj_get(root, "error") != NULL) {
				yyjson_val *error = yyjson_obj_get(root, "error");
				int64_t code = 0;
				const char *message = json_string(error, "message");

				code = yyjson_get_int(json_obj_get(error, "code"));
				tau_err_set(err, code == -32601 ? TAU_ERR_UNSUPPORTED : TAU_ERR_PROVIDER,
							"mcp", "MCP error %lld: %s", (long long)code,
							message != NULL ? message : "unknown error");
				yyjson_doc_free(doc);
				rc = err != NULL ? err->code : TAU_ERR_PROVIDER;
				break;
			}
			if (yyjson_obj_get(root, "result") == NULL) {
				yyjson_doc_free(doc);
				tau_err_set(err, TAU_ERR_JSON, "mcp", "MCP response has no result");
				rc = TAU_ERR_JSON;
				break;
			}
			response->doc = doc;
			response->value = root;
			rc = TAU_OK;
			break;
		}
	}
	tau_str_free(&line);
	return rc;
}

static int header_value(const tau_buf *headers, const char *name, tau_str *out, tau_err *err) {
	size_t offset = 0;
	size_t name_len = strlen(name);

	tau_str_clear(out);
	while (offset < headers->len) {
		size_t end = offset;
		size_t line_len;
		const char *line;

		while (end < headers->len && headers->data[end] != '\n') {
			end++;
		}
		line = (const char *)headers->data + offset;
		line_len = end - offset;
		if (line_len != 0 && line[line_len - 1] == '\r') {
			line_len--;
		}
		if (line_len > name_len && strncasecmp(line, name, name_len) == 0 &&
			line[name_len] == ':') {
			size_t start = name_len + 1;
			size_t value_len;

			while (start < line_len && (line[start] == ' ' || line[start] == '\t')) {
				start++;
			}
			value_len = line_len - start;
			if (tau_str_append(out, line + start, value_len, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			return TAU_OK;
		}
		offset = end < headers->len ? end + 1 : headers->len;
	}
	return TAU_OK;
}

static int match_response_value(yyjson_val *value, int id, tau_mcp_response *response,
								tau_err *err) {
	yyjson_val *id_value;
	yyjson_val *error;
	int64_t got;

	if (!yyjson_is_obj(value)) {
		return TAU_ERR_AGAIN;
	}
	id_value = yyjson_obj_get(value, "id");
	if (id_value == NULL || !yyjson_is_int(id_value)) {
		return TAU_ERR_AGAIN;
	}
	got = yyjson_get_int(id_value);
	if (got != id) {
		return TAU_ERR_AGAIN;
	}
	error = yyjson_obj_get(value, "error");
	if (error != NULL) {
		const char *message = json_string(error, "message");
		int64_t code = 0;

		code = yyjson_get_int(json_obj_get(error, "code"));
		tau_err_set(err, code == -32601 ? TAU_ERR_UNSUPPORTED : TAU_ERR_PROVIDER, "mcp",
					"MCP error %lld: %s", (long long)code,
					message != NULL ? message : "unknown error");
		return err != NULL ? err->code : TAU_ERR_PROVIDER;
	}
	if (yyjson_obj_get(value, "result") == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "mcp", "MCP response has no result");
		return TAU_ERR_JSON;
	}
	response->value = value;
	return TAU_OK;
}

static int response_from_json_doc(yyjson_doc *doc, int id, tau_mcp_response *response,
								  tau_err *err) {
	yyjson_val *root = yyjson_doc_get_root(doc);

	response->doc = NULL;
	response->value = NULL;
	if (root == NULL) {
		yyjson_doc_free(doc);
		tau_err_set(err, TAU_ERR_JSON, "mcp", "empty MCP HTTP response");
		return TAU_ERR_JSON;
	}
	if (yyjson_is_obj(root)) {
		int rc = match_response_value(root, id, response, err);

		if (rc == TAU_OK) {
			response->doc = doc;
			return TAU_OK;
		}
		yyjson_doc_free(doc);
		return rc == TAU_ERR_AGAIN ? TAU_ERR_PARSE : rc;
	}
	if (yyjson_is_arr(root)) {
		yyjson_arr_iter iter;
		yyjson_val *item;

		yyjson_arr_iter_init(root, &iter);
		while ((item = yyjson_arr_iter_next(&iter)) != NULL) {
			int rc = match_response_value(item, id, response, err);

			if (rc == TAU_OK) {
				response->doc = doc;
				return TAU_OK;
			}
			if (rc != TAU_ERR_AGAIN) {
				yyjson_doc_free(doc);
				return rc;
			}
		}
	}
	yyjson_doc_free(doc);
	tau_err_set(err, TAU_ERR_PARSE, "mcp", "MCP HTTP response did not match request id %d", id);
	return TAU_ERR_PARSE;
}

static int response_from_sse(const tau_buf *body, int id, tau_mcp_response *response,
							 tau_err *err) {
	tau_str data;
	size_t offset = 0;
	int rc = TAU_ERR_PARSE;

	tau_str_init(&data);
	while (offset <= body->len) {
		size_t end = offset;
		size_t line_len;
		const char *line;

		while (end < body->len && body->data[end] != '\n') {
			end++;
		}
		line = (const char *)body->data + offset;
		line_len = end - offset;
		if (line_len != 0 && line[line_len - 1] == '\r') {
			line_len--;
		}
		if (line_len == 0) {
			if (data.len != 0) {
				yyjson_doc *doc = yyjson_read_opts((char *)data.data, data.len,
												   YYJSON_READ_NOFLAG, NULL, NULL);

				tau_str_clear(&data);
				if (doc != NULL) {
					rc = response_from_json_doc(doc, id, response, err);
					if (rc == TAU_OK) {
						break;
					}
					if (rc != TAU_ERR_PARSE) {
						break;
					}
				}
			}
		} else if (line_len > 5 && strncmp(line, "data:", 5) == 0) {
			size_t start = 5;

			if (start < line_len && line[start] == ' ') {
				start++;
			}
			if (data.len != 0) {
				if (tau_str_append_cstr(&data, "\n", err) != TAU_OK) {
					rc = err != NULL ? err->code : TAU_ERR_NOMEM;
					break;
				}
			}
			if (tau_str_append(&data, line + start, line_len - start, err) != TAU_OK) {
				rc = err != NULL ? err->code : TAU_ERR_NOMEM;
				break;
			}
		}
		if (end >= body->len) {
			break;
		}
		offset = end + 1;
	}
	if (rc == TAU_ERR_PARSE && data.len != 0) {
		yyjson_doc *doc = yyjson_read_opts((char *)data.data, data.len, YYJSON_READ_NOFLAG,
										   NULL, NULL);

		if (doc != NULL) {
			rc = response_from_json_doc(doc, id, response, err);
		}
	}
	if (rc == TAU_ERR_PARSE) {
		tau_err_set(err, TAU_ERR_PARSE, "mcp", "MCP SSE response did not match request id %d", id);
	}
	tau_str_free(&data);
	return rc;
}

typedef struct {
	tau_buf headers;
	tau_buf body;
	long status;
	bool complete;
	bool failed;
	tau_err error;
	tau_sched *sched;
} http_capture;

static void http_capture_headers(const char *data, size_t len, void *ctx) {
	http_capture *capture = (http_capture *)ctx;

	if (capture->headers.len + len > TAU_MCP_MAX_HEADER_BYTES) {
		capture->failed = true;
		return;
	}
	if (tau_buf_append(&capture->headers, data, len, NULL) != TAU_OK) {
		capture->failed = true;
		return;
	}
}

static void http_capture_body(const char *data, size_t len, void *ctx) {
	http_capture *capture = (http_capture *)ctx;

	if (capture->body.len + len > TAU_MCP_MAX_MESSAGE_BYTES) {
		capture->failed = true;
		return;
	}
	if (tau_buf_append(&capture->body, data, len, NULL) != TAU_OK) {
		capture->failed = true;
		return;
	}
}

static void http_capture_done(long status, const tau_err *err, void *ctx) {
	http_capture *capture = (http_capture *)ctx;

	capture->status = status;
	capture->complete = true;
	if (err != NULL) {
		capture->error = *err;
	}
	if (capture->sched != NULL) {
		tau_sched_stop(capture->sched);
	}
}

static int build_http_headers(tau_mcp_server *server, const char *method, char ***out,
							  size_t *out_count, tau_err *err) {
	size_t count = server->http_header_count + 5;
	char **headers;
	size_t index = 0;
	size_t i;

	*out = NULL;
	*out_count = 0;
	headers = (char **)calloc(count, sizeof(*headers));
	if (headers == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory building HTTP headers");
		return TAU_ERR_NOMEM;
	}
	headers[index] = mcp_dup_cstr("Accept: application/json, text/event-stream", err);
	if (headers[index] == NULL) {
		goto fail;
	}
	index++;
	if (strcmp(method, "POST") == 0) {
		headers[index] = mcp_dup_cstr("Content-Type: application/json", err);
		if (headers[index] == NULL) {
			goto fail;
		}
		index++;
	}
	if (server->session_id != NULL) {
		tau_str header;

		tau_str_init(&header);
		if (tau_str_appendf(&header, err, "Mcp-Session-Id: %s", server->session_id) != TAU_OK) {
			tau_str_free(&header);
			goto fail;
		}
		headers[index] = mcp_dup_n(header.data, header.len, err);
		tau_str_free(&header);
		if (headers[index] == NULL) {
			goto fail;
		}
		index++;
	}
	if (server->protocol_version != NULL) {
		tau_str header;

		tau_str_init(&header);
		if (tau_str_appendf(&header, err, "MCP-Protocol-Version: %s",
							server->protocol_version) != TAU_OK) {
			tau_str_free(&header);
			goto fail;
		}
		headers[index] = mcp_dup_n(header.data, header.len, err);
		tau_str_free(&header);
		if (headers[index] == NULL) {
			goto fail;
		}
		index++;
	}
	for (i = 0; i < server->http_header_count; i++) {
		headers[index] = mcp_dup_cstr(server->http_headers[i], err);
		if (headers[index] == NULL) {
			goto fail;
		}
		index++;
	}
	*out = headers;
	*out_count = index;
	return TAU_OK;

fail:
	free_string_list(headers, index + 1);
	return err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
}

static bool body_contains(const tau_buf *body, const char *needle) {
	size_t needle_len = strlen(needle);
	size_t i;

	if (body == NULL || body->data == NULL || needle_len == 0 || body->len < needle_len) {
		return false;
	}
	for (i = 0; i + needle_len <= body->len; i++) {
		if (memcmp(body->data + i, needle, needle_len) == 0) {
			return true;
		}
	}
	return false;
}

static int http_perform(tau_mcp_manager *manager, tau_mcp_server *server, const char *method,
						const void *body, size_t body_len, bool expect_response, int id,
						tau_mcp_response *response, tau_err *err) {
	tau_sched sched;
	tau_http_client client;
	tau_http_handle *handle = NULL;
	tau_http_request request;
	tau_http_callbacks callbacks;
	http_capture capture;
	char **headers = NULL;
	size_t header_count = 0;
	tau_str session;
	tau_str content_type;
	bool sched_ready = false;
	bool http_ready = false;
	int rc;

	memset(&sched, 0, sizeof(sched));
	memset(&client, 0, sizeof(client));
	memset(&capture, 0, sizeof(capture));
	tau_buf_init(&capture.headers);
	tau_buf_init(&capture.body);
	tau_err_clear(&capture.error);
	capture.sched = &sched;
	tau_str_init(&session);
	tau_str_init(&content_type);

	rc = build_http_headers(server, method, &headers, &header_count, err);
	if (rc != TAU_OK) {
		goto done;
	}
	memset(&request, 0, sizeof(request));
	request.method = method;
	request.url = server->config.url;
	request.headers = (const char *const *)headers;
	request.body = body;
	request.body_len = body_len;
	request.connect_timeout_ms = server->config.timeout_ms < 10000u
									? (long)server->config.timeout_ms
									: 10000;
	request.total_timeout_ms = (long)server->config.timeout_ms;
	request.user_agent = "tau/" "0.1.0";
	memset(&callbacks, 0, sizeof(callbacks));
	callbacks.on_headers = http_capture_headers;
	callbacks.on_body = http_capture_body;
	callbacks.on_complete = http_capture_done;

	rc = tau_sched_init(&sched, err);
	if (rc != TAU_OK) {
		goto done;
	}
	sched_ready = true;
	rc = tau_http_init(&client, &sched, err);
	if (rc != TAU_OK) {
		goto done;
	}
	http_ready = true;
	handle = tau_http_start(&client, &request, &callbacks, &capture, err);
	if (handle == NULL) {
		rc = err != NULL ? err->code : TAU_ERR_IO;
		goto done;
	}
	rc = tau_sched_run(&sched);
	if (rc != TAU_OK) {
		tau_err_set(err, rc, "mcp", "HTTP scheduler failed");
		goto done;
	}
	tau_http_handle_free(handle);
	handle = NULL;
	if (!capture.complete) {
		tau_err_set(err, TAU_ERR_IO, "mcp", "MCP HTTP request did not complete");
		rc = TAU_ERR_IO;
		goto done;
	}
	if (capture.failed) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "MCP HTTP response is too large");
		rc = TAU_ERR_NOMEM;
		goto done;
	}
	if (capture.error.code != TAU_OK) {
		if (err != NULL) {
			*err = capture.error;
		}
		rc = capture.error.code;
		goto done;
	}
	if (header_value(&capture.headers, "Mcp-Session-Id", &session, err) != TAU_OK) {
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		goto done;
	}
	if (session.len != 0) {
		char *copy = mcp_dup_n(session.data, session.len, err);

		if (copy == NULL) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			goto done;
		}
		free(server->session_id);
		server->session_id = copy;
	}
	if (capture.status < 200 || capture.status >= 300) {
		size_t snippet = capture.body.len > 200 ? 200 : capture.body.len;

		tau_err_set(err, TAU_ERR_PROVIDER, "mcp",
					"MCP HTTP request failed with status %ld: %.*s", capture.status,
					(int)snippet, capture.body.data != NULL ? (const char *)capture.body.data : "");
		rc = TAU_ERR_PROVIDER;
		goto done;
	}
	if (!expect_response) {
		rc = TAU_OK;
		goto done;
	}
	if (capture.status == 202 || capture.status == 204) {
		tau_err_set(err, TAU_ERR_PROVIDER, "mcp",
					"MCP server accepted request %s without a response", method);
		rc = TAU_ERR_PROVIDER;
		goto done;
	}
	rc = header_value(&capture.headers, "Content-Type", &content_type, err);
	if (rc != TAU_OK) {
		goto done;
	}
	if (content_type.len != 0 &&
		(strncasecmp(content_type.data, "text/event-stream", 17) == 0 ||
		 strncasecmp(content_type.data, "application/json", 16) == 0)) {
		if (strncasecmp(content_type.data, "text/event-stream", 17) == 0) {
			rc = response_from_sse(&capture.body, id, response, err);
		} else {
			yyjson_doc *doc = yyjson_read_opts((char *)capture.body.data, capture.body.len,
											   YYJSON_READ_NOFLAG, NULL, NULL);

			if (doc == NULL) {
				tau_err_set(err, TAU_ERR_JSON, "mcp", "invalid MCP HTTP JSON response");
				rc = TAU_ERR_JSON;
			} else {
				rc = response_from_json_doc(doc, id, response, err);
			}
		}
	} else if (body_contains(&capture.body, "event:")) {
		rc = response_from_sse(&capture.body, id, response, err);
	} else {
		yyjson_doc *doc = yyjson_read_opts((char *)capture.body.data, capture.body.len,
										   YYJSON_READ_NOFLAG, NULL, NULL);

		if (doc == NULL) {
			tau_err_set(err, TAU_ERR_JSON, "mcp", "MCP HTTP response is not JSON");
			rc = TAU_ERR_JSON;
		} else {
			rc = response_from_json_doc(doc, id, response, err);
		}
	}

done:
	if (handle != NULL) {
		tau_http_handle_free(handle);
	}
	if (http_ready) {
		tau_http_free(&client);
	}
	if (sched_ready) {
		tau_sched_free(&sched);
	}
	free_string_list(headers, header_count);
	tau_buf_free(&capture.headers);
	tau_buf_free(&capture.body);
	tau_str_free(&session);
	tau_str_free(&content_type);
	(void)manager;
	return rc;
}

static int http_exchange(tau_mcp_manager *manager, tau_mcp_server *server, const char *body,
						 size_t len, int id, tau_mcp_response *response, tau_err *err) {
	return http_perform(manager, server, "POST", body, len, true, id, response, err);
}

static int http_notify(tau_mcp_manager *manager, tau_mcp_server *server, const char *body,
					   size_t len, tau_err *err) {
	return http_perform(manager, server, "POST", body, len, false, 0, NULL, err);
}

static int http_close_session(tau_mcp_manager *manager, tau_mcp_server *server) {
	tau_err ignored;

	if (server->session_id == NULL) {
		return TAU_OK;
	}
	tau_err_clear(&ignored);
	return http_perform(manager, server, "DELETE", NULL, 0, false, 0, NULL, &ignored);
}

static int stdio_notify(tau_mcp_server *server, const char *body, size_t len, tau_err *err) {
	uint64_t deadline = tau_now_ms() + server->config.timeout_ms;
	int rc = write_all(server, body, len, deadline, err);

	if (rc == TAU_OK) {
		rc = write_all(server, "\n", 1, deadline, err);
	}
	return rc;
}

static int request_doc(tau_mcp_manager *manager, tau_mcp_server *server,
					   yyjson_mut_doc *doc, int id, tau_mcp_response *response, tau_err *err) {
	char *body;
	size_t len = 0;
	int rc;

	body = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &len);
	if (body == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory encoding MCP request");
		return TAU_ERR_NOMEM;
	}
	if (config_is_http(&server->config)) {
		rc = http_exchange(manager, server, body, len, id, response, err);
	} else {
		rc = stdio_exchange(server, body, len, id, response, err);
	}
	free(body);
	return rc;
}

static int notify_doc(tau_mcp_manager *manager, tau_mcp_server *server, yyjson_mut_doc *doc,
					  tau_err *err) {
	char *body;
	size_t len = 0;
	int rc;

	body = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &len);
	if (body == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory encoding MCP notification");
		return TAU_ERR_NOMEM;
	}
	if (config_is_http(&server->config)) {
		rc = http_notify(manager, server, body, len, err);
	} else {
		rc = stdio_notify(server, body, len, err);
	}
	free(body);
	return rc;
}

static int tool_name_taken(tau_mcp_manager *manager, const char *name) {
	size_t i;

	for (i = 0; i < manager->tool_count; i++) {
		if (strcmp(manager->tools[i]->name, name) == 0) {
			return 1;
		}
	}
	return 0;
}

static int make_tool_name(tau_mcp_manager *manager, const char *server_name,
						  const char *tool_name, char **out, tau_err *err) {
	size_t server_len = strlen(server_name);
	size_t tool_len = strlen(tool_name);
	size_t raw_len = 5 + server_len + 2 + tool_len;
	char *raw;
	size_t i;
	size_t out_index = 0;

	if (raw_len == (size_t)-1) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "tool name is too large");
		return TAU_ERR_NOMEM;
	}
	raw = (char *)malloc(raw_len + 1);
	if (raw == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory creating tool name");
		return TAU_ERR_NOMEM;
	}
	memcpy(raw, "mcp__", 5);
	out_index = 5;
	for (i = 0; i < server_len; i++) {
		unsigned char ch = (unsigned char)server_name[i];

		raw[out_index++] = (char)((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
										  (ch >= '0' && ch <= '9') || ch == '_'
									  ? ch
									  : '_');
	}
	raw[out_index++] = '_';
	raw[out_index++] = '_';
	for (i = 0; i < tool_len; i++) {
		unsigned char ch = (unsigned char)tool_name[i];

		raw[out_index++] = (char)((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
										  (ch >= '0' && ch <= '9') || ch == '_'
									  ? ch
									  : '_');
	}
	raw[out_index] = '\0';
	if (out_index <= TAU_MCP_MAX_TOOL_NAME && !tool_name_taken(manager, raw)) {
		*out = raw;
		return TAU_OK;
	}
	{
		char input[1024];
		unsigned char digest[32];
		char hex[65];
		size_t input_len = server_len + 1 + tool_len;
		size_t keep = TAU_MCP_MAX_TOOL_NAME - 9;
		char *hashed;

		if (input_len >= sizeof(input)) {
			free(raw);
			tau_err_set(err, TAU_ERR_INVALID, "mcp", "MCP tool name is too long");
			return TAU_ERR_INVALID;
		}
		memcpy(input, server_name, server_len);
		input[server_len] = '\0';
		memcpy(input + server_len + 1, tool_name, tool_len);
		tau_sha256_sum(input, input_len, digest);
		tau_sha256_hex(digest, hex);
		hashed = (char *)malloc(TAU_MCP_MAX_TOOL_NAME + 1);
		if (hashed == NULL) {
			free(raw);
			tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory creating tool name");
			return TAU_ERR_NOMEM;
		}
		if (keep > out_index) {
			keep = out_index;
		}
		memcpy(hashed, raw, keep);
		hashed[keep] = '_';
		memcpy(hashed + keep + 1, hex, 8);
		hashed[keep + 9] = '\0';
		free(raw);
		*out = hashed;
	}
	return TAU_OK;
}

static int schema_to_string(yyjson_val *schema, char **out, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	char *text;
	size_t len = 0;

	*out = NULL;
	if (!yyjson_is_obj(schema)) {
		tau_err_set(err, TAU_ERR_JSON, "mcp", "MCP tool inputSchema must be an object");
		return TAU_ERR_JSON;
	}
	doc = yyjson_mut_doc_new(NULL);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory normalizing tool schema");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_val_mut_copy(doc, schema);
	if (root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory normalizing tool schema");
		return TAU_ERR_NOMEM;
	}
	{
		yyjson_mut_val *type = yyjson_mut_obj_get(root, "type");

		if (type == NULL) {
			(void)yyjson_mut_obj_add_strcpy(doc, root, "type", "object");
		} else if (!yyjson_mut_equals_str(type, "object")) {
			yyjson_mut_doc_free(doc);
			tau_err_set(err, TAU_ERR_JSON, "mcp",
						"MCP tool inputSchema type must be object");
			return TAU_ERR_JSON;
		}
	}
	if (yyjson_mut_obj_get(root, "properties") == NULL) {
		(void)yyjson_mut_obj_add_val(doc, root, "properties", yyjson_mut_obj(doc));
	}
	yyjson_mut_doc_set_root(doc, root);
	text = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &len);
	yyjson_mut_doc_free(doc);
	if (text == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory writing tool schema");
		return TAU_ERR_NOMEM;
	}
	(void)len;
	*out = text;
	return TAU_OK;
}

static int manager_add_tool(tau_mcp_manager *manager, tau_mcp_server *server,
							const char *remote_name, const char *description,
							const char *schema) {
	tau_mcp_tool *tool;

	if (manager->tool_count == manager->tool_cap) {
		size_t cap = manager->tool_cap == 0 ? 8 : manager->tool_cap * 2;
		tau_mcp_tool **grown;

		if (cap < manager->tool_cap || cap > ((size_t)-1) / sizeof(*grown)) {
			return 0;
		}
		grown = (tau_mcp_tool **)realloc(manager->tools, cap * sizeof(*grown));
		if (grown == NULL) {
			return 0;
		}
		manager->tools = grown;
		manager->tool_cap = cap;
	}
	tool = (tau_mcp_tool *)calloc(1, sizeof(*tool));
	if (tool == NULL) {
		return 0;
	}
	tool->manager = manager;
	tool->server = server;
	manager->tools[manager->tool_count++] = tool;
	tool->remote_name = mcp_dup_cstr(remote_name, NULL);
	tool->description = mcp_dup_cstr(description != NULL ? description : "MCP tool", NULL);
	tool->schema = mcp_dup_cstr(schema, NULL);
	if (tool->remote_name == NULL || tool->description == NULL || tool->schema == NULL) {
		free(tool->remote_name);
		free(tool->description);
		free(tool->schema);
		free(tool);
		manager->tool_count--;
		return 0;
	}
	return 1;
}

static void manager_remove_server_tools(tau_mcp_manager *manager, tau_mcp_server *server) {
	size_t i = 0;
	size_t write = 0;

	for (i = 0; i < manager->tool_count; i++) {
		tau_mcp_tool *tool = manager->tools[i];

		if (tool->server == server) {
			free(tool->remote_name);
			free(tool->name);
			free(tool->description);
			free(tool->schema);
			free(tool);
		} else {
			manager->tools[write++] = tool;
		}
	}
	manager->tool_count = write;
}

static int server_list_tools(tau_mcp_manager *manager, tau_mcp_server *server, tau_err *err) {
	char *cursor = NULL;
	unsigned page;

	for (page = 0; page < TAU_MCP_MAX_LIST_PAGES; page++) {
		yyjson_mut_doc *request = yyjson_mut_doc_new(NULL);
		yyjson_mut_val *root;
		yyjson_mut_val *params;
		tau_mcp_response response;
		yyjson_val *result;
		yyjson_val *tools;
		yyjson_arr_iter iter;
		yyjson_val *item;
		const char *next_cursor;
		int id;
		int rc;

		if (request == NULL) {
			free(cursor);
			tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory listing MCP tools");
			return TAU_ERR_NOMEM;
		}
		id = manager->next_id++;
		root = yyjson_mut_obj(request);
		params = yyjson_mut_obj(request);
		if (root == NULL || params == NULL) {
			yyjson_mut_doc_free(request);
			free(cursor);
			tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory listing MCP tools");
			return TAU_ERR_NOMEM;
		}
		if (!yyjson_mut_obj_add_strcpy(request, root, "jsonrpc", "2.0") ||
			!yyjson_mut_obj_add_int(request, root, "id", id) ||
			!yyjson_mut_obj_add_strcpy(request, root, "method", "tools/list") ||
			(cursor != NULL &&
			 !yyjson_mut_obj_add_strcpy(request, params, "cursor", cursor))) {
			yyjson_mut_doc_free(request);
			free(cursor);
			tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory listing MCP tools");
			return TAU_ERR_NOMEM;
		}
		(void)yyjson_mut_obj_add_val(request, root, "params", params);
		yyjson_mut_doc_set_root(request, root);
		memset(&response, 0, sizeof(response));
		rc = request_doc(manager, server, request, id, &response, err);
		yyjson_mut_doc_free(request);
		if (rc != TAU_OK) {
			free(cursor);
			return rc;
		}
		result = json_obj_get(response.value, "result");
		tools = json_obj_get(result, "tools");
		if (result == NULL || !yyjson_is_obj(result) || tools == NULL ||
			!yyjson_is_arr(tools)) {
			yyjson_doc_free(response.doc);
			free(cursor);
			tau_err_set(err, TAU_ERR_JSON, "mcp", "invalid tools/list response");
			return TAU_ERR_JSON;
		}
		yyjson_arr_iter_init(tools, &iter);
		while ((item = yyjson_arr_iter_next(&iter)) != NULL) {
			const char *remote_name = json_string(item, "name");
			const char *description = json_string(item, "description");
			yyjson_val *schema = json_obj_get(item, "inputSchema");
			char *public_name = NULL;
			char *schema_text = NULL;

			if (remote_name == NULL || remote_name[0] == '\0') {
				yyjson_doc_free(response.doc);
				free(cursor);
				tau_err_set(err, TAU_ERR_JSON, "mcp", "MCP tool has no name");
				return TAU_ERR_JSON;
			}
			if (config_tool_hidden(&server->config, remote_name)) {
				continue;
			}
			rc = schema_to_string(schema, &schema_text, err);
			if (rc != TAU_OK) {
				yyjson_doc_free(response.doc);
				free(cursor);
				return rc;
			}
			rc = make_tool_name(manager, server->config.name, remote_name, &public_name, err);
			if (rc != TAU_OK) {
				free(schema_text);
				yyjson_doc_free(response.doc);
				free(cursor);
				return rc;
			}
			if (!manager_add_tool(manager, server, remote_name, description, schema_text)) {
				free(public_name);
				free(schema_text);
				yyjson_doc_free(response.doc);
				free(cursor);
				tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory adding MCP tool");
				return TAU_ERR_NOMEM;
			}
			manager->tools[manager->tool_count - 1]->name = public_name;
			free(schema_text);
		}
		next_cursor = json_string(result, "nextCursor");
		free(cursor);
		cursor = NULL;
		if (next_cursor != NULL && next_cursor[0] != '\0') {
			cursor = mcp_dup_cstr(next_cursor, err);
			if (cursor == NULL) {
				yyjson_doc_free(response.doc);
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		}
		yyjson_doc_free(response.doc);
		if (cursor == NULL) {
			return TAU_OK;
		}
	}
	free(cursor);
	tau_err_set(err, TAU_ERR_PROVIDER, "mcp", "MCP tools/list exceeded pagination limit");
	return TAU_ERR_PROVIDER;
}

static int server_initialize(tau_mcp_manager *manager, tau_mcp_server *server, tau_err *err) {
	yyjson_mut_doc *request = yyjson_mut_doc_new(NULL);
	yyjson_mut_val *root;
	yyjson_mut_val *params;
	yyjson_mut_val *capabilities;
	yyjson_mut_val *client_info;
	tau_mcp_response response;
	yyjson_val *result;
	yyjson_val *capabilities_value;
	yyjson_val *protocol_version;
	bool has_tools = false;
	int id;
	int rc;

	if (request == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory initializing MCP server");
		return TAU_ERR_NOMEM;
	}
	id = manager->next_id++;
	root = yyjson_mut_obj(request);
	params = yyjson_mut_obj(request);
	capabilities = yyjson_mut_obj(request);
	client_info = yyjson_mut_obj(request);
	if (root == NULL || params == NULL || capabilities == NULL || client_info == NULL ||
		!yyjson_mut_obj_add_strcpy(request, root, "jsonrpc", "2.0") ||
		!yyjson_mut_obj_add_int(request, root, "id", id) ||
		!yyjson_mut_obj_add_strcpy(request, root, "method", "initialize") ||
		!yyjson_mut_obj_add_strcpy(request, params, "protocolVersion", TAU_MCP_PROTOCOL_VERSION) ||
		!yyjson_mut_obj_add_val(request, params, "capabilities", capabilities) ||
		!yyjson_mut_obj_add_strcpy(request, client_info, "name", "tau") ||
		!yyjson_mut_obj_add_strcpy(request, client_info, "version", "0.1.0") ||
		!yyjson_mut_obj_add_val(request, params, "clientInfo", client_info) ||
		!yyjson_mut_obj_add_val(request, root, "params", params)) {
		yyjson_mut_doc_free(request);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory initializing MCP server");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(request, root);
	memset(&response, 0, sizeof(response));
	rc = request_doc(manager, server, request, id, &response, err);
	yyjson_mut_doc_free(request);
	if (rc != TAU_OK) {
		return rc;
	}
	result = json_obj_get(response.value, "result");
	protocol_version = json_obj_get(result, "protocolVersion");
	capabilities_value = json_obj_get(result, "capabilities");
	if (result == NULL || !yyjson_is_obj(result) || protocol_version == NULL ||
		!yyjson_is_str(protocol_version) || capabilities_value == NULL ||
		!yyjson_is_obj(capabilities_value)) {
		yyjson_doc_free(response.doc);
		tau_err_set(err, TAU_ERR_JSON, "mcp", "invalid initialize response from MCP server");
		return TAU_ERR_JSON;
	}
	free(server->protocol_version);
	server->protocol_version = mcp_dup_cstr(yyjson_get_str(protocol_version), err);
	if (server->protocol_version == NULL) {
		yyjson_doc_free(response.doc);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	{
		yyjson_val *resources = json_obj_get(capabilities_value, "resources");
		yyjson_val *tools = json_obj_get(capabilities_value, "tools");

		server->resources = resources != NULL && yyjson_is_obj(resources);
		has_tools = tools != NULL && yyjson_is_obj(tools);
	}
	yyjson_doc_free(response.doc);

	{
		yyjson_mut_doc *notify = yyjson_mut_doc_new(NULL);
		yyjson_mut_val *notify_root;
		yyjson_mut_val *notify_params;

		if (notify == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory initializing MCP server");
			return TAU_ERR_NOMEM;
		}
		notify_root = yyjson_mut_obj(notify);
		notify_params = yyjson_mut_obj(notify);
		if (notify_root == NULL || notify_params == NULL ||
			!yyjson_mut_obj_add_strcpy(notify, notify_root, "jsonrpc", "2.0") ||
			!yyjson_mut_obj_add_strcpy(notify, notify_root, "method",
									   "notifications/initialized") ||
			!yyjson_mut_obj_add_val(notify, notify_root, "params", notify_params)) {
			yyjson_mut_doc_free(notify);
			tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory initializing MCP server");
			return TAU_ERR_NOMEM;
		}
		yyjson_mut_doc_set_root(notify, notify_root);
		rc = notify_doc(manager, server, notify, err);
		yyjson_mut_doc_free(notify);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	if (has_tools) {
		rc = server_list_tools(manager, server, err);
	}
	return rc;
}

static int server_connect(tau_mcp_manager *manager, tau_mcp_server *server, tau_err *err) {
	int rc;

	if (config_is_http(&server->config)) {
		rc = resolve_http_headers(server, err);
		if (rc != TAU_OK) {
			return rc;
		}
	} else {
		rc = stdio_start(manager, server, err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	rc = server_initialize(manager, server, err);
	if (rc != TAU_OK) {
		server_close(server);
		manager_remove_server_tools(manager, server);
	}
	return rc;
}

static bool manager_has_resources(const tau_mcp_manager *manager) {
	size_t i;

	for (i = 0; i < manager->server_count; i++) {
		if (manager->servers[i]->resources) {
			return true;
		}
	}
	return false;
}

static int manager_connect_all(tau_mcp_manager *manager, tau_err *err) {
	size_t i;

	for (i = 0; i < manager->server_count; i++) {
		tau_mcp_server *server = manager->servers[i];
		tau_err connect_err;
		int rc;

		if (!server->config.enabled) {
			continue;
		}
		tau_err_clear(&connect_err);
		rc = server_connect(manager, server, &connect_err);
		if (rc == TAU_ERR_NOMEM) {
			*err = connect_err;
			return rc;
		}
		if (rc != TAU_OK) {
			manager_warnf(manager, "mcp: server \"%s\" unavailable: %s", server->config.name,
						  connect_err.message[0] != '\0' ? connect_err.message
														 : tau_err_code_name(rc));
		}
	}
	return TAU_OK;
}

static int manager_load_default(tau_mcp_manager *manager, const char *agent_dir,
								bool project_trusted, tau_err *err) {
	tau_str path;
	int rc;

	tau_str_init(&path);
	if (agent_dir != NULL && agent_dir[0] != '\0') {
		rc = tau_path_join(&path, agent_dir, "mcp.json", err);
		if (rc == TAU_OK) {
			rc = manager_load_file_into(manager, path.data, false, err);
		}
	} else {
		rc = TAU_OK;
	}
	tau_str_free(&path);
	if (rc != TAU_OK) {
		return rc;
	}
	if (project_trusted) {
		return manager_load_path_optional(manager, manager->cwd, ".pi/mcp.json", false, err);
	}
	return TAU_OK;
}

int tau_mcp_manager_load(const char *cwd, const char *agent_dir, bool project_trusted,
						 bool disabled, tau_mcp_warn_fn warn, void *warn_ctx,
						 tau_mcp_manager **out, tau_err *err) {
	tau_mcp_manager *manager;
	int rc;

	if (cwd == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "null cwd or output");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	rc = manager_new(cwd, warn, warn_ctx, &manager, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (!disabled) {
		rc = manager_load_default(manager, agent_dir, project_trusted, err);
		if (rc == TAU_OK) {
			rc = manager_connect_all(manager, err);
		}
	}
	if (rc != TAU_OK) {
		tau_mcp_manager_free(manager);
		return rc;
	}
	*out = manager;
	return TAU_OK;
}

int tau_mcp_manager_load_file(const char *cwd, const char *path, tau_mcp_warn_fn warn,
							  void *warn_ctx, tau_mcp_manager **out, tau_err *err) {
	tau_mcp_manager *manager;
	int rc;

	if (cwd == NULL || path == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "null cwd, path, or output");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	rc = manager_new(cwd, warn, warn_ctx, &manager, err);
	if (rc != TAU_OK) {
		return rc;
	}
	rc = manager_load_file_into(manager, path, true, err);
	if (rc == TAU_OK) {
		rc = manager_connect_all(manager, err);
	}
	if (rc != TAU_OK) {
		tau_mcp_manager_free(manager);
		return rc;
	}
	*out = manager;
	return TAU_OK;
}

size_t tau_mcp_manager_tool_count(const tau_mcp_manager *manager) {
	if (manager == NULL) {
		return 0;
	}
	return manager->tool_count + (manager_has_resources(manager) ? 3u : 0u);
}

static int add_result_text(tau_agent_tool_result *result, const char *text, size_t len,
						   tau_err *err) {
	int rc = tau_agent_tool_result_append_text(result, text, len, err);

	if (rc == TAU_OK) {
		rc = tau_agent_tool_result_add_text(result, text, len, err);
	}
	return rc;
}

static bool text_mime_type(const char *mime) {
	if (mime == NULL) {
		return false;
	}
	return strncmp(mime, "text/", 5) == 0 || strcmp(mime, "application/json") == 0 ||
		   strstr(mime, "+json") != NULL || strstr(mime, "+xml") != NULL;
}

static int add_resource_content(tau_agent_tool_result *result, yyjson_val *resource,
								bool label, tau_err *err) {
	const char *uri = json_string(resource, "uri");
	const char *mime = json_string(resource, "mimeType");
	const char *text = json_string(resource, "text");
	const char *blob = json_string(resource, "blob");

	if (label && uri != NULL) {
		tau_str label_text;
		int rc;

		tau_str_init(&label_text);
		rc = tau_str_appendf(&label_text, err, "%s:", uri);
		if (rc == TAU_OK) {
			rc = add_result_text(result, label_text.data, label_text.len, err);
		}
		tau_str_free(&label_text);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	if (text != NULL) {
		return add_result_text(result, text, strlen(text), err);
	}
	if (blob != NULL) {
		tau_buf data;
		int rc;

		tau_buf_init(&data);
		rc = tau_base64_decode(blob, strlen(blob), &data, err);
		if (rc != TAU_OK) {
			tau_buf_free(&data);
			return rc;
		}
		if (mime != NULL && strncmp(mime, "image/", 6) == 0) {
			rc = tau_agent_tool_result_add_image(result, mime, data.data, data.len, err);
		} else if (text_mime_type(mime)) {
			rc = add_result_text(result, (const char *)data.data, data.len, err);
		} else {
			tau_str omitted;
			int rc2;

			tau_str_init(&omitted);
			rc2 = tau_str_appendf(&omitted, err,
								  "[Binary resource %s (%s, %zu bytes) omitted]",
								  uri != NULL ? uri : "unknown",
								  mime != NULL ? mime : "unknown type", data.len);
			if (rc2 == TAU_OK) {
				rc2 = add_result_text(result, omitted.data, omitted.len, err);
			}
			tau_str_free(&omitted);
			rc = rc2;
		}
		tau_buf_free(&data);
		return rc;
	}
	return add_result_text(result, "[Empty MCP resource content]",
						   strlen("[Empty MCP resource content]"), err);
}

static int add_tool_content_block(tau_agent_tool_result *result, yyjson_val *block,
								  tau_err *err) {
	const char *type = json_string(block, "type");

	if (type == NULL) {
		return add_result_text(result, "[Unsupported MCP content]",
						   strlen("[Unsupported MCP content]"), err);
	}
	if (strcmp(type, "text") == 0) {
		const char *text = json_string(block, "text");

		return add_result_text(result, text != NULL ? text : "",
							   text != NULL ? strlen(text) : 0, err);
	}
	if (strcmp(type, "image") == 0) {
		const char *data = json_string(block, "data");
		const char *mime = json_string(block, "mimeType");
		tau_buf decoded;
		int rc;

		if (data == NULL || mime == NULL) {
			return add_result_text(result, "[Invalid MCP image content]",
						   strlen("[Invalid MCP image content]"), err);
		}
		tau_buf_init(&decoded);
		rc = tau_base64_decode(data, strlen(data), &decoded, err);
		if (rc == TAU_OK) {
			rc = tau_agent_tool_result_add_image(result, mime, decoded.data, decoded.len, err);
		}
		tau_buf_free(&decoded);
		return rc;
	}
	if (strcmp(type, "audio") == 0) {
		const char *mime = json_string(block, "mimeType");
		tau_str text;
		int rc;

		tau_str_init(&text);
		rc = tau_str_appendf(&text, err, "[audio %s omitted]",
							 mime != NULL ? mime : "unknown type");
		if (rc == TAU_OK) {
			rc = add_result_text(result, text.data, text.len, err);
		}
		tau_str_free(&text);
		return rc;
	}
	if (strcmp(type, "resource_link") == 0) {
		const char *uri = json_string(block, "uri");
		const char *name = json_string(block, "name");
		const char *mime = json_string(block, "mimeType");
		tau_str text;
		int rc;

		tau_str_init(&text);
		rc = tau_str_appendf(&text, err, "[Resource %s \"%s\"%s%s]", uri != NULL ? uri : "",
							 name != NULL ? name : "",
							 mime != NULL ? " (" : "",
							 mime != NULL ? mime : "");
		if (rc == TAU_OK && mime != NULL) {
			rc = tau_str_append_cstr(&text, ")", err);
		}
		if (rc == TAU_OK) {
			rc = add_result_text(result, text.data, text.len, err);
		}
		tau_str_free(&text);
		return rc;
	}
	if (strcmp(type, "resource") == 0) {
		yyjson_val *resource = json_obj_get(block, "resource");

		return add_resource_content(result, resource, false, err);
	}
	{
		tau_str text;
		int rc;

		tau_str_init(&text);
		rc = tau_str_appendf(&text, err, "[unsupported MCP content %s]", type);
		if (rc == TAU_OK) {
			rc = add_result_text(result, text.data, text.len, err);
		}
		tau_str_free(&text);
		return rc;
	}
}

static int set_json_text(tau_agent_tool_result *result, yyjson_mut_doc *doc, tau_err *err) {
	char *text;
	size_t len = 0;
	int rc;

	text = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &len);
	if (text == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory writing MCP result");
		return TAU_ERR_NOMEM;
	}
	rc = tau_agent_tool_result_set_text(result, text, len, err);
	if (rc == TAU_OK) {
		rc = tau_agent_tool_result_add_text(result, text, len, err);
	}
	free(text);
	return rc;
}

static int parse_arguments_object(const char *text, yyjson_doc **out_doc, yyjson_val **out_root,
								  tau_err *err) {
	const char *source = text != NULL && text[0] != '\0' ? text : "{}";
	char *mutable_source;
	yyjson_doc *doc;
	yyjson_val *root;

	*out_doc = NULL;
	*out_root = NULL;
	mutable_source = mcp_dup_cstr(source, err);
	if (mutable_source == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	doc = yyjson_read_opts(mutable_source, strlen(mutable_source), YYJSON_READ_NOFLAG, NULL,
						   NULL);
	free(mutable_source);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "invalid tool arguments JSON");
		return TAU_ERR_INVALID;
	}
	root = yyjson_doc_get_root(doc);
	if (root == NULL || !yyjson_is_obj(root)) {
		yyjson_doc_free(doc);
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "tool arguments must be a JSON object");
		return TAU_ERR_INVALID;
	}
	*out_doc = doc;
	*out_root = root;
	return TAU_OK;
}

static int optional_string_argument(yyjson_val *arguments, const char *key, const char **out,
									tau_err *err) {
	yyjson_val *value = json_obj_get(arguments, key);

	*out = NULL;
	if (value == NULL || yyjson_is_null(value)) {
		return TAU_OK;
	}
	if (!yyjson_is_str(value)) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "argument \"%s\" must be a string", key);
		return TAU_ERR_INVALID;
	}
	*out = yyjson_get_str(value);
	return TAU_OK;
}

static int mcp_tool_execute(tau_agent *agent, const tau_agent_tool_call *call,
							tau_agent_tool_result *result, void *userdata, tau_err *err) {
	tau_mcp_tool *tool = (tau_mcp_tool *)userdata;
	tau_mcp_manager *manager;
	yyjson_doc *args_doc = NULL;
	yyjson_val *args_root;
	yyjson_mut_doc *request = NULL;
	yyjson_mut_val *root;
	yyjson_mut_val *params;
	yyjson_mut_val *arguments;
	tau_mcp_response response;
	yyjson_val *mcp_result;
	yyjson_val *content;
	yyjson_val *structured;
	bool is_error = false;
	int id;
	int rc;

	(void)agent;
	if (tool == NULL || tool->server == NULL || tool->manager == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "invalid MCP tool");
		return TAU_ERR_INVALID;
	}
	manager = tool->manager;
	rc = parse_arguments_object(call != NULL ? call->arguments_json : NULL, &args_doc,
								&args_root, err);
	if (rc != TAU_OK) {
		return rc;
	}
	request = yyjson_mut_doc_new(NULL);
	if (request == NULL) {
		yyjson_doc_free(args_doc);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory calling MCP tool");
		return TAU_ERR_NOMEM;
	}
	id = manager->next_id++;
	root = yyjson_mut_obj(request);
	params = yyjson_mut_obj(request);
	arguments = yyjson_val_mut_copy(request, args_root);
	if (root == NULL || params == NULL || arguments == NULL ||
		!yyjson_mut_obj_add_strcpy(request, root, "jsonrpc", "2.0") ||
		!yyjson_mut_obj_add_int(request, root, "id", id) ||
		!yyjson_mut_obj_add_strcpy(request, root, "method", "tools/call") ||
		!yyjson_mut_obj_add_strcpy(request, params, "name", tool->remote_name) ||
		!yyjson_mut_obj_add_val(request, params, "arguments", arguments) ||
		!yyjson_mut_obj_add_val(request, root, "params", params)) {
		yyjson_mut_doc_free(request);
		yyjson_doc_free(args_doc);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory calling MCP tool");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(request, root);
	memset(&response, 0, sizeof(response));
	rc = request_doc(manager, tool->server, request, id, &response, err);
	yyjson_mut_doc_free(request);
	yyjson_doc_free(args_doc);
	if (rc != TAU_OK) {
		return rc;
	}
	mcp_result = json_obj_get(response.value, "result");
	if (mcp_result == NULL || !yyjson_is_obj(mcp_result)) {
		yyjson_doc_free(response.doc);
		tau_err_set(err, TAU_ERR_JSON, "mcp", "invalid tools/call response");
		return TAU_ERR_JSON;
	}
	content = json_obj_get(mcp_result, "content");
	structured = json_obj_get(mcp_result, "structuredContent");
	{
		yyjson_val *error_value = json_obj_get(mcp_result, "isError");

		if (error_value != NULL) {
			if (!yyjson_is_bool(error_value)) {
				yyjson_doc_free(response.doc);
				tau_err_set(err, TAU_ERR_JSON, "mcp", "tools/call isError must be a boolean");
				return TAU_ERR_JSON;
			}
			is_error = yyjson_get_bool(error_value);
		}
	}
	if (content != NULL) {
		yyjson_arr_iter iter;
		yyjson_val *block;

		if (!yyjson_is_arr(content)) {
			yyjson_doc_free(response.doc);
			tau_err_set(err, TAU_ERR_JSON, "mcp", "tools/call content must be an array");
			return TAU_ERR_JSON;
		}
		yyjson_arr_iter_init(content, &iter);
		while ((block = yyjson_arr_iter_next(&iter)) != NULL) {
			rc = add_tool_content_block(result, block, err);
			if (rc != TAU_OK) {
				yyjson_doc_free(response.doc);
				return rc;
			}
		}
	}
	if ((content == NULL || yyjson_arr_size(content) == 0) && structured != NULL) {
		char *text;
		size_t text_len = 0;

		text = yyjson_val_write(structured, YYJSON_WRITE_PRETTY, &text_len);
		if (text == NULL) {
			yyjson_doc_free(response.doc);
			tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory writing structured tool result");
			return TAU_ERR_NOMEM;
		}
		rc = add_result_text(result, text, text_len, err);
		free(text);
		if (rc != TAU_OK) {
			yyjson_doc_free(response.doc);
			return rc;
		}
	}
	if (is_error) {
		result->is_error = true;
		if (result->part_len == 0 && result->text_len == 0) {
			rc = add_result_text(result, "MCP tool reported an error",
								 strlen("MCP tool reported an error"), err);
			if (rc != TAU_OK) {
				yyjson_doc_free(response.doc);
				return rc;
			}
		}
	}
	{
		yyjson_mut_doc *details = yyjson_mut_doc_new(NULL);
		yyjson_mut_val *details_root;
		char *details_text;

		if (details != NULL) {
			details_root = yyjson_mut_obj(details);
			if (details_root != NULL &&
				yyjson_mut_obj_add_strcpy(details, details_root, "server",
										  tool->server->config.name) &&
				yyjson_mut_obj_add_strcpy(details, details_root, "tool", tool->remote_name)) {
				yyjson_mut_doc_set_root(details, details_root);
				details_text = yyjson_mut_write(details, YYJSON_WRITE_NOFLAG, NULL);
				if (details_text != NULL) {
					(void)tau_agent_tool_result_set_details(result, details_text, NULL);
					free(details_text);
				}
			}
			yyjson_mut_doc_free(details);
		}
	}
	yyjson_doc_free(response.doc);
	return TAU_OK;
}

static bool output_has_tool_name(const tau_agent_tool *tools, size_t count, const char *name) {
	size_t i;

	for (i = 0; i < count; i++) {
		if (tools[i].name != NULL && strcmp(tools[i].name, name) == 0) {
			return true;
		}
	}
	return false;
}

static tau_mcp_server *find_resource_server(tau_mcp_manager *manager, const char *name) {
	tau_mcp_server *server = find_server(manager, name);

	return server != NULL && server->resources ? server : NULL;
}

static bool add_copied_json_field(yyjson_mut_doc *doc, yyjson_mut_val *object,
								  yyjson_val *source, const char *key) {
	yyjson_val *value = json_obj_get(source, key);
	yyjson_mut_val *copy;

	if (value == NULL) {
		return true;
	}
	copy = yyjson_val_mut_copy(doc, value);
	return copy != NULL && yyjson_mut_obj_add_val(doc, object, key, copy);
}

static int append_resource_item(yyjson_mut_doc *doc, yyjson_mut_val *array, yyjson_val *item,
								const char *server_name, bool template, tau_err *err) {
	const char *id_key = template ? "uriTemplate" : "uri";
	const char *id = json_string(item, id_key);
	const char *name = json_string(item, "name");
	yyjson_mut_val *out;

	if (id == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "mcp", "MCP %s has no %s",
					template ? "resource template" : "resource", id_key);
		return TAU_ERR_JSON;
	}
	out = yyjson_mut_obj(doc);
	if (out == NULL ||
		!yyjson_mut_obj_add_strcpy(doc, out, id_key, id) ||
		!yyjson_mut_obj_add_strcpy(doc, out, "server", server_name) ||
		!add_copied_json_field(doc, out, item, "name") ||
		!add_copied_json_field(doc, out, item, "title") ||
		!add_copied_json_field(doc, out, item, "description") ||
		!add_copied_json_field(doc, out, item, "mimeType") ||
		!add_copied_json_field(doc, out, item, "size")) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory building resource list");
		return TAU_ERR_NOMEM;
	}
	if (name == NULL && !yyjson_mut_obj_add_strcpy(doc, out, "name", id)) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory building resource list");
		return TAU_ERR_NOMEM;
	}
	if (!yyjson_mut_arr_append(array, out)) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory building resource list");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int request_list_page(tau_mcp_manager *manager, tau_mcp_server *server, bool templates,
							 const char *cursor, yyjson_doc **out_doc, yyjson_val **out_result,
							 char **out_next_cursor, tau_err *err) {
	const char *method = templates ? "resources/templates/list" : "resources/list";
	yyjson_mut_doc *request = yyjson_mut_doc_new(NULL);
	yyjson_mut_val *root;
	yyjson_mut_val *params;
	tau_mcp_response response;
	yyjson_val *result;
	const char *next;
	int id;
	int rc;

	*out_doc = NULL;
	*out_result = NULL;
	*out_next_cursor = NULL;
	if (request == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory listing MCP resources");
		return TAU_ERR_NOMEM;
	}
	id = manager->next_id++;
	root = yyjson_mut_obj(request);
	params = yyjson_mut_obj(request);
	if (root == NULL || params == NULL ||
		!yyjson_mut_obj_add_strcpy(request, root, "jsonrpc", "2.0") ||
		!yyjson_mut_obj_add_int(request, root, "id", id) ||
		!yyjson_mut_obj_add_strcpy(request, root, "method", method) ||
		(cursor != NULL && !yyjson_mut_obj_add_strcpy(request, params, "cursor", cursor)) ||
		!yyjson_mut_obj_add_val(request, root, "params", params)) {
		yyjson_mut_doc_free(request);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory listing MCP resources");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(request, root);
	memset(&response, 0, sizeof(response));
	rc = request_doc(manager, server, request, id, &response, err);
	yyjson_mut_doc_free(request);
	if (rc != TAU_OK) {
		return rc;
	}
	result = json_obj_get(response.value, "result");
	if (result == NULL || !yyjson_is_obj(result)) {
		yyjson_doc_free(response.doc);
		tau_err_set(err, TAU_ERR_JSON, "mcp", "invalid %s response", method);
		return TAU_ERR_JSON;
	}
	next = json_string(result, "nextCursor");
	if (next != NULL && next[0] != '\0') {
		*out_next_cursor = mcp_dup_cstr(next, err);
		if (*out_next_cursor == NULL) {
			yyjson_doc_free(response.doc);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	*out_doc = response.doc;
	*out_result = result;
	return TAU_OK;
}

static int append_page_items(yyjson_mut_doc *doc, yyjson_mut_val *array, yyjson_val *result,
							 const char *key, const char *server_name, bool templates,
							 tau_err *err) {
	yyjson_val *items = json_obj_get(result, key);
	yyjson_arr_iter iter;
	yyjson_val *item;

	if (items == NULL) {
		return TAU_OK;
	}
	if (!yyjson_is_arr(items)) {
		tau_err_set(err, TAU_ERR_JSON, "mcp", "MCP %s must be an array", key);
		return TAU_ERR_JSON;
	}
	yyjson_arr_iter_init(items, &iter);
	while ((item = yyjson_arr_iter_next(&iter)) != NULL) {
		int rc = append_resource_item(doc, array, item, server_name, templates, err);

		if (rc != TAU_OK) {
			return rc;
		}
	}
	return TAU_OK;
}

static int resource_list_one(tau_mcp_manager *manager, tau_mcp_server *server, bool templates,
							 const char *cursor, yyjson_mut_doc **out, tau_err *err) {
	const char *key = templates ? "resourceTemplates" : "resources";
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *array;
	yyjson_doc *page_doc = NULL;
	yyjson_val *page_result = NULL;
	char *next_cursor = NULL;
	int rc;

	*out = NULL;
	doc = yyjson_mut_doc_new(NULL);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory listing MCP resources");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	array = yyjson_mut_arr(doc);
	if (root == NULL || array == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory listing MCP resources");
		return TAU_ERR_NOMEM;
	}
	rc = request_list_page(manager, server, templates, cursor, &page_doc, &page_result,
						   &next_cursor, err);
	if (rc == TAU_ERR_UNSUPPORTED && templates) {
		rc = TAU_OK;
	} else if (rc == TAU_OK) {
		rc = append_page_items(doc, array, page_result, key, server->config.name, templates, err);
	}
	if (page_doc != NULL) {
		yyjson_doc_free(page_doc);
	}
	if (rc != TAU_OK) {
		free(next_cursor);
		yyjson_mut_doc_free(doc);
		return rc;
	}
	if (!yyjson_mut_obj_add_strcpy(doc, root, "server", server->config.name) ||
		!yyjson_mut_obj_add_val(doc, root, key, array)) {
		free(next_cursor);
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory listing MCP resources");
		return TAU_ERR_NOMEM;
	}
	if (next_cursor != NULL) {
		bool ok = yyjson_mut_obj_add_strcpy(doc, root, "nextCursor", next_cursor);

		free(next_cursor);
		if (!ok) {
			yyjson_mut_doc_free(doc);
			tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory listing MCP resources");
			return TAU_ERR_NOMEM;
		}
	}
	yyjson_mut_doc_set_root(doc, root);
	*out = doc;
	return TAU_OK;
}

static int append_resource_error(yyjson_mut_doc *doc, yyjson_mut_val *array,
								 const char *server_name, const char *message) {
	yyjson_mut_val *error = yyjson_mut_obj(doc);

	return error != NULL && yyjson_mut_obj_add_strcpy(doc, error, "server", server_name) &&
		   yyjson_mut_obj_add_strcpy(doc, error, "error", message) &&
		   yyjson_mut_arr_append(array, error);
}

static int resource_list_all(tau_mcp_manager *manager, bool templates, yyjson_mut_doc **out,
							 tau_err *err) {
	const char *key = templates ? "resourceTemplates" : "resources";
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *array;
	yyjson_mut_val *errors;
	size_t i;

	*out = NULL;
	doc = yyjson_mut_doc_new(NULL);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory listing MCP resources");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	array = yyjson_mut_arr(doc);
	errors = yyjson_mut_arr(doc);
	if (root == NULL || array == NULL || errors == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory listing MCP resources");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < manager->server_count; i++) {
		tau_mcp_server *server = manager->servers[i];
		char *cursor = NULL;
		unsigned page;

		if (!server->resources) {
			continue;
		}
		for (page = 0; page < TAU_MCP_MAX_LIST_PAGES; page++) {
			yyjson_doc *page_doc = NULL;
			yyjson_val *page_result = NULL;
			char *next_cursor = NULL;
			int rc;

			rc = request_list_page(manager, server, templates, cursor, &page_doc, &page_result,
								   &next_cursor, err);
			free(cursor);
			cursor = NULL;
			if (rc == TAU_ERR_UNSUPPORTED && templates) {
				if (page_doc != NULL) {
					yyjson_doc_free(page_doc);
				}
				free(next_cursor);
				break;
			}
			if (rc != TAU_OK) {
				tau_err local = *err;

				if (page_doc != NULL) {
					yyjson_doc_free(page_doc);
				}
				free(next_cursor);
				if (!append_resource_error(doc, errors, server->config.name, local.message)) {
					yyjson_mut_doc_free(doc);
					tau_err_set(err, TAU_ERR_NOMEM, "mcp",
								"out of memory building resource list");
					return TAU_ERR_NOMEM;
				}
				break;
			}
			rc = append_page_items(doc, array, page_result, key, server->config.name,
								   templates, err);
			yyjson_doc_free(page_doc);
			if (rc != TAU_OK) {
				free(next_cursor);
				yyjson_mut_doc_free(doc);
				return rc;
			}
			cursor = next_cursor;
			if (cursor == NULL) {
				break;
			}
		}
		free(cursor);
	}
	if (!yyjson_mut_obj_add_val(doc, root, key, array) ||
		!yyjson_mut_obj_add_val(doc, root, "errors", errors)) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory building resource list");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	*out = doc;
	return TAU_OK;
}

static int resource_list_execute(tau_mcp_manager *manager, bool templates,
								 const tau_agent_tool_call *call,
								 tau_agent_tool_result *result, tau_err *err) {
	yyjson_doc *args_doc = NULL;
	yyjson_val *args;
	const char *server_name = NULL;
	const char *cursor = NULL;
	yyjson_mut_doc *out = NULL;
	int rc;

	rc = parse_arguments_object(call != NULL ? call->arguments_json : NULL, &args_doc, &args,
								err);
	if (rc != TAU_OK) {
		return rc;
	}
	rc = optional_string_argument(args, "server", &server_name, err);
	if (rc == TAU_OK) {
		rc = optional_string_argument(args, "cursor", &cursor, err);
	}
	if (rc == TAU_OK && server_name != NULL && server_name[0] == '\0') {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "server must not be empty");
		rc = TAU_ERR_INVALID;
	}
	if (rc == TAU_OK && cursor != NULL && cursor[0] == '\0') {
		cursor = NULL;
	}
	if (rc == TAU_OK) {
		if (server_name != NULL) {
			tau_mcp_server *server = find_resource_server(manager, server_name);

			if (server == NULL) {
				tau_err_set(err, TAU_ERR_INVALID, "mcp",
							"MCP server \"%s\" is not connected or has no resources", server_name);
				rc = TAU_ERR_INVALID;
			} else {
				rc = resource_list_one(manager, server, templates, cursor, &out, err);
			}
		} else if (cursor != NULL) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp",
						"cursor requires a server argument");
			rc = TAU_ERR_INVALID;
		} else {
			rc = resource_list_all(manager, templates, &out, err);
		}
	}
	if (rc == TAU_OK) {
		rc = set_json_text(result, out, err);
	}
	if (out != NULL) {
		yyjson_mut_doc_free(out);
	}
	yyjson_doc_free(args_doc);
	return rc;
}

static int list_resources_execute(tau_agent *agent, const tau_agent_tool_call *call,
								  tau_agent_tool_result *result, void *userdata, tau_err *err) {
	(void)agent;
	return resource_list_execute((tau_mcp_manager *)userdata, false, call, result, err);
}

static int list_resource_templates_execute(tau_agent *agent, const tau_agent_tool_call *call,
										   tau_agent_tool_result *result, void *userdata,
										   tau_err *err) {
	(void)agent;
	return resource_list_execute((tau_mcp_manager *)userdata, true, call, result, err);
}

static int read_resource_execute(tau_agent *agent, const tau_agent_tool_call *call,
								 tau_agent_tool_result *result, void *userdata, tau_err *err) {
	tau_mcp_manager *manager = (tau_mcp_manager *)userdata;
	yyjson_doc *args_doc = NULL;
	yyjson_val *args;
	const char *server_name = NULL;
	const char *uri = NULL;
	tau_mcp_server *server;
	yyjson_mut_doc *request = NULL;
	yyjson_mut_val *root;
	yyjson_mut_val *params;
	tau_mcp_response response;
	yyjson_val *mcp_result;
	yyjson_val *contents;
	size_t content_count;
	size_t index = 0;
	yyjson_arr_iter iter;
	yyjson_val *item;
	int id;
	int rc;

	(void)agent;
	rc = parse_arguments_object(call != NULL ? call->arguments_json : NULL, &args_doc, &args,
								err);
	if (rc != TAU_OK) {
		return rc;
	}
	rc = optional_string_argument(args, "server", &server_name, err);
	if (rc == TAU_OK) {
		rc = optional_string_argument(args, "uri", &uri, err);
	}
	if (rc != TAU_OK) {
		yyjson_doc_free(args_doc);
		return rc;
	}
	if (server_name == NULL || server_name[0] == '\0' || uri == NULL || uri[0] == '\0') {
		yyjson_doc_free(args_doc);
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "server and uri are required");
		return TAU_ERR_INVALID;
	}
	server = find_resource_server(manager, server_name);
	if (server == NULL) {
		yyjson_doc_free(args_doc);
		tau_err_set(err, TAU_ERR_INVALID, "mcp",
					"MCP server \"%s\" is not connected or has no resources", server_name);
		return TAU_ERR_INVALID;
	}
	request = yyjson_mut_doc_new(NULL);
	if (request == NULL) {
		yyjson_doc_free(args_doc);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory reading MCP resource");
		return TAU_ERR_NOMEM;
	}
	id = manager->next_id++;
	root = yyjson_mut_obj(request);
	params = yyjson_mut_obj(request);
	if (root == NULL || params == NULL ||
		!yyjson_mut_obj_add_strcpy(request, root, "jsonrpc", "2.0") ||
		!yyjson_mut_obj_add_int(request, root, "id", id) ||
		!yyjson_mut_obj_add_strcpy(request, root, "method", "resources/read") ||
		!yyjson_mut_obj_add_strcpy(request, params, "uri", uri) ||
		!yyjson_mut_obj_add_val(request, root, "params", params)) {
		yyjson_mut_doc_free(request);
		yyjson_doc_free(args_doc);
		tau_err_set(err, TAU_ERR_NOMEM, "mcp", "out of memory reading MCP resource");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(request, root);
	memset(&response, 0, sizeof(response));
	rc = request_doc(manager, server, request, id, &response, err);
	yyjson_mut_doc_free(request);
	yyjson_doc_free(args_doc);
	if (rc != TAU_OK) {
		return rc;
	}
	mcp_result = json_obj_get(response.value, "result");
	contents = json_obj_get(mcp_result, "contents");
	if (mcp_result == NULL || !yyjson_is_obj(mcp_result) || contents == NULL ||
		!yyjson_is_arr(contents)) {
		yyjson_doc_free(response.doc);
		tau_err_set(err, TAU_ERR_JSON, "mcp", "invalid resources/read response");
		return TAU_ERR_JSON;
	}
	content_count = yyjson_arr_size(contents);
	if (content_count == 0) {
		tau_str empty;
		int rc2;

		tau_str_init(&empty);
		rc2 = tau_str_appendf(&empty, err, "Resource %s is empty.", uri);
		if (rc2 == TAU_OK) {
			rc2 = add_result_text(result, empty.data, empty.len, err);
		}
		tau_str_free(&empty);
		yyjson_doc_free(response.doc);
		return rc2;
	}
	yyjson_arr_iter_init(contents, &iter);
	while ((item = yyjson_arr_iter_next(&iter)) != NULL) {
		rc = add_resource_content(result, item, content_count > 1, err);
		if (rc != TAU_OK) {
			yyjson_doc_free(response.doc);
			return rc;
		}
		index++;
	}
	(void)index;
	yyjson_doc_free(response.doc);
	return TAU_OK;
}

static const char *const list_resources_schema =
	"{\"type\":\"object\",\"properties\":{\"server\":{\"type\":\"string\"},"
	"\"cursor\":{\"type\":\"string\"}},\"additionalProperties\":false}";
static const char *const list_templates_schema =
	"{\"type\":\"object\",\"properties\":{\"server\":{\"type\":\"string\"},"
	"\"cursor\":{\"type\":\"string\"}},\"additionalProperties\":false}";
static const char *const read_resource_schema =
	"{\"type\":\"object\",\"properties\":{\"server\":{\"type\":\"string\"},"
	"\"uri\":{\"type\":\"string\"}},\"required\":[\"server\",\"uri\"],"
	"\"additionalProperties\":false}";

int tau_mcp_manager_append_agent_tools(tau_mcp_manager *manager, tau_agent_tool *out,
									   size_t cap, size_t *count, tau_err *err) {
	size_t i;

	if (manager == NULL || out == NULL || count == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "invalid tool output");
		return TAU_ERR_INVALID;
	}
	if (*count > cap) {
		tau_err_set(err, TAU_ERR_INVALID, "mcp", "invalid MCP tool count");
		return TAU_ERR_INVALID;
	}
	for (i = 0; i < manager->tool_count; i++) {
		tau_mcp_tool *mcp_tool = manager->tools[i];
		tau_agent_tool *tool;

		if (mcp_tool->name == NULL) {
			continue;
		}
		if (output_has_tool_name(out, *count, mcp_tool->name)) {
			manager_warnf(manager, "mcp: tool \\\"%s\\\" conflicts with an existing tool",
						  mcp_tool->name);
			continue;
		}
		if (*count == cap) {
			tau_err_set(err, TAU_ERR_INVALID, "mcp", "not enough room for MCP tools");
			return TAU_ERR_INVALID;
		}
		tool = &out[(*count)++];
		memset(tool, 0, sizeof(*tool));
		tool->name = mcp_tool->name;
		tool->description = mcp_tool->description;
		tool->parameters_json = mcp_tool->schema;
		tool->execution_mode = TAU_AGENT_TOOL_EXEC_INHERIT;
		tool->execute = mcp_tool_execute;
		tool->userdata = mcp_tool;
	}
	if (manager_has_resources(manager)) {
		struct resource_tool_def {
			const char *name;
			const char *description;
			const char *schema;
			int (*execute)(tau_agent *, const tau_agent_tool_call *, tau_agent_tool_result *,
						   void *, tau_err *);
		};
		const struct resource_tool_def definitions[3] = {
			{"list_mcp_resources", "List resources exposed by connected MCP servers.",
			 list_resources_schema, list_resources_execute},
			{"list_mcp_resource_templates",
			 "List resource templates exposed by connected MCP servers.",
			 list_templates_schema, list_resource_templates_execute},
			{"read_mcp_resource", "Read a resource from a connected MCP server.",
			 read_resource_schema, read_resource_execute},
		};
		size_t definition_index;

		for (definition_index = 0; definition_index < 3; definition_index++) {
			const struct resource_tool_def *definition = &definitions[definition_index];
			tau_agent_tool *tool;

			if (output_has_tool_name(out, *count, definition->name)) {
				manager_warnf(manager, "mcp: tool \\\"%s\\\" conflicts with an existing tool",
							  definition->name);
				continue;
			}
			if (*count == cap) {
				tau_err_set(err, TAU_ERR_INVALID, "mcp", "not enough room for MCP tools");
				return TAU_ERR_INVALID;
			}
			tool = &out[(*count)++];
			memset(tool, 0, sizeof(*tool));
			tool->name = definition->name;
			tool->description = definition->description;
			tool->parameters_json = definition->schema;
			tool->execution_mode = TAU_AGENT_TOOL_EXEC_INHERIT;
			tool->execute = definition->execute;
			tool->userdata = manager;
		}
	}
	return TAU_OK;
}

void tau_mcp_manager_free(tau_mcp_manager *manager) {
	size_t i;

	if (manager == NULL) {
		return;
	}
	for (i = 0; i < manager->tool_count; i++) {
		free(manager->tools[i]->remote_name);
		free(manager->tools[i]->name);
		free(manager->tools[i]->description);
		free(manager->tools[i]->schema);
		free(manager->tools[i]);
	}
	free(manager->tools);
	for (i = 0; i < manager->server_count; i++) {
		if (manager->servers[i]->session_id != NULL &&
			config_is_http(&manager->servers[i]->config)) {
			(void)http_close_session(manager, manager->servers[i]);
		}
		server_free(manager->servers[i]);
	}
	free(manager->servers);
	free(manager->cwd);
	free(manager);
}
