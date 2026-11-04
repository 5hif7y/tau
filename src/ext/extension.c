#include "ext/extension.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__unix__) || defined(__APPLE__)
#include <dlfcn.h>
#endif

#include "agent/agent.h"

struct tau_extension_context {
	tau_extension_host *host;
	tau_agent *agent;
	const tau_agent_tool_call *call;
};

struct tau_extension_result {
	tau_agent_tool_result *result;
};

static char *dup_string(const char *text, tau_err *err) {
	size_t len;
	char *copy;

	if (text == NULL) {
		text = "";
	}
	len = strlen(text);
	if (len == (size_t)-1) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "string is too large");
		return NULL;
	}
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "out of memory");
		return NULL;
	}
	memcpy(copy, text, len + 1);
	return copy;
}

void tau_extension__set_public_error(tau_error *error, const tau_err *err) {
	if (error == NULL) {
		return;
	}
	error->code = (tau_status)(err != NULL ? err->code : TAU_ERR_STATE);
	if (err != NULL && err->message[0] != '\0') {
		(void)snprintf(error->message, sizeof(error->message), "%s", err->message);
	} else {
		error->message[0] = '\0';
	}
}

static void set_public_error(tau_error *error, tau_err_code code, const char *message) {
	if (error == NULL) {
		return;
	}
	error->code = (tau_status)code;
	(void)snprintf(error->message, sizeof(error->message), "%s", message != NULL ? message : "");
}

static int grow_tools(tau_extension_host *host, tau_err *err) {
	tau_ext_tool_slot **next;
	size_t cap;

	if (host->tool_count < host->tool_cap) {
		return TAU_OK;
	}
	cap = host->tool_cap == 0 ? 8 : host->tool_cap * 2;
	if (cap < host->tool_cap || cap > ((size_t)-1) / sizeof(*next)) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "too many extension tools");
		return TAU_ERR_NOMEM;
	}
	next = (tau_ext_tool_slot **)realloc(host->tools, cap * sizeof(*next));
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "out of memory growing extension tools");
		return TAU_ERR_NOMEM;
	}
	host->tools = next;
	host->tool_cap = cap;
	return TAU_OK;
}

static void free_tool_slot(tau_ext_tool_slot *slot) {
	if (slot == NULL) {
		return;
	}
	free(slot->name);
	free(slot->description);
	free(slot->parameters_json);
	free(slot);
}

struct tau_extension_command_result {
	char *prompt;
	char *error;
};

static char *dup_bytes(const char *text, size_t len, tau_err *err) {
	char *copy;

	if (text == NULL && len != 0) {
		tau_err_set(err, TAU_ERR_INVALID, "extension", "null command result string");
		return NULL;
	}
	if (len == (size_t)-1) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "command result string is too large");
		return NULL;
	}
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "out of memory copying command result");
		return NULL;
	}
	if (len != 0) {
		memcpy(copy, text, len);
	}
	copy[len] = '\0';
	return copy;
}

void tau_extension_command_result_free(tau_extension_command_result *result) {
	if (result == NULL) {
		return;
	}
	free(result->prompt);
	free(result->error);
	free(result);
}

const char *tau_extension_command_result_prompt(const tau_extension_command_result *result) {
	return result != NULL ? result->prompt : NULL;
}

const char *tau_extension_command_result_error(const tau_extension_command_result *result) {
	return result != NULL ? result->error : NULL;
}

tau_status tau_extension_command_result_set_prompt(tau_extension_command_result *result,
												   const char *prompt, size_t len) {
	tau_err err;
	char *copy;

	if (result == NULL) {
		return TAU_STATUS_INVALID;
	}
	tau_err_clear(&err);
	copy = dup_bytes(prompt, len, &err);
	if (copy == NULL) {
		return (tau_status)(err.code != TAU_OK ? err.code : TAU_ERR_NOMEM);
	}
	free(result->prompt);
	result->prompt = copy;
	return TAU_STATUS_OK;
}

tau_status tau_extension_command_result_set_error(tau_extension_command_result *result,
												  const char *error, size_t len) {
	tau_err err;
	char *copy;

	if (result == NULL) {
		return TAU_STATUS_INVALID;
	}
	tau_err_clear(&err);
	copy = dup_bytes(error, len, &err);
	if (copy == NULL) {
		return (tau_status)(err.code != TAU_OK ? err.code : TAU_ERR_NOMEM);
	}
	free(result->error);
	result->error = copy;
	return TAU_STATUS_OK;
}

static int grow_commands(tau_extension_host *host, tau_err *err) {
	tau_ext_command_slot **next;
	size_t cap;

	if (host->command_count < host->command_cap) {
		return TAU_OK;
	}
	cap = host->command_cap == 0 ? 4 : host->command_cap * 2;
	if (cap < host->command_cap || cap > ((size_t)-1) / sizeof(*next)) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "too many extension commands");
		return TAU_ERR_NOMEM;
	}
	next = (tau_ext_command_slot **)realloc(host->commands, cap * sizeof(*next));
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "out of memory growing extension commands");
		return TAU_ERR_NOMEM;
	}
	host->commands = next;
	host->command_cap = cap;
	return TAU_OK;
}

static void free_command_slot(tau_ext_command_slot *slot) {
	if (slot == NULL) {
		return;
	}
	free(slot->base_name);
	free(slot->name);
	free(slot->description);
	free(slot);
}

static bool command_name_taken(const tau_extension_host *host, const char *name) {
	size_t i;

	for (i = 0; i < host->command_count; i++) {
		if (strcmp(host->commands[i]->name, name) == 0) {
			return true;
		}
	}
	return false;
}

static char *make_invocation_name(const tau_extension_host *host, const char *base,
								  tau_err *err) {
	size_t occurrence = 1;
	size_t suffix;
	size_t i;
	tau_str candidate;
	int rc;

	for (i = 0; i < host->command_count; i++) {
		if (strcmp(host->commands[i]->base_name, base) == 0) {
			occurrence++;
		}
	}
	tau_str_init(&candidate);
	if (occurrence == 1) {
		rc = tau_str_set(&candidate, base, strlen(base), err);
	} else {
		rc = tau_str_appendf(&candidate, err, "%s:%zu", base, occurrence);
	}
	if (rc != TAU_OK) {
		tau_str_free(&candidate);
		return NULL;
	}
	if (!command_name_taken(host, candidate.data)) {
		return candidate.data;
	}
	suffix = occurrence;
	for (;;) {
		char *name;

		suffix++;
		tau_str_free(&candidate);
		tau_str_init(&candidate);
		if (tau_str_appendf(&candidate, err, "%s:%zu", base, suffix) != TAU_OK) {
			tau_str_free(&candidate);
			return NULL;
		}
		name = candidate.data;
		if (!command_name_taken(host, name)) {
			return name;
		}
	}
}

int tau_extension_host__register_command(tau_extension_host *host,
										 const tau_extension_command *command, tau_err *err) {
	tau_ext_command_slot *slot;
	int rc;

	if (host == NULL || command == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "extension", "null extension host or command");
		return TAU_ERR_INVALID;
	}
	if (command->abi_version != TAU_EXTENSION_ABI_VERSION) {
		tau_err_set(err, TAU_ERR_INVALID, "extension",
					"command ABI version %u is not supported (expected %u)",
					(unsigned)command->abi_version, (unsigned)TAU_EXTENSION_ABI_VERSION);
		return TAU_ERR_INVALID;
	}
	if (command->name == NULL || command->name[0] == '\0' || command->execute == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "extension",
					"command requires a name and execute callback");
		return TAU_ERR_INVALID;
	}
	slot = (tau_ext_command_slot *)calloc(1, sizeof(*slot));
	if (slot == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "out of memory creating extension command");
		return TAU_ERR_NOMEM;
	}
	slot->host = host;
	slot->base_name = dup_string(command->name, err);
	slot->description = dup_string(command->description, err);
	slot->name = make_invocation_name(host, command->name, err);
	if (slot->base_name == NULL || slot->description == NULL || slot->name == NULL) {
		free_command_slot(slot);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	slot->command = *command;
	slot->command.name = slot->name;
	slot->command.description = slot->description;
	rc = grow_commands(host, err);
	if (rc != TAU_OK) {
		free_command_slot(slot);
		return rc;
	}
	host->commands[host->command_count++] = slot;
	return TAU_OK;
}

void tau_extension_host__truncate_commands(tau_extension_host *host, size_t count) {
	if (host == NULL) {
		return;
	}
	if (count > host->command_count) {
		count = host->command_count;
	}
	while (host->command_count > count) {
		free_command_slot(host->commands[--host->command_count]);
	}
}

int tau_extension_host__register_tool(tau_extension_host *host,
									  const tau_extension_tool *tool, tau_err *err) {
	tau_ext_tool_slot *slot;
	size_t i;
	int rc;

	if (host == NULL || tool == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "extension", "null extension host or tool");
		return TAU_ERR_INVALID;
	}
	if (tool->abi_version != TAU_EXTENSION_ABI_VERSION) {
		tau_err_set(err, TAU_ERR_INVALID, "extension",
					"tool ABI version %u is not supported (expected %u)",
					(unsigned)tool->abi_version, (unsigned)TAU_EXTENSION_ABI_VERSION);
		return TAU_ERR_INVALID;
	}
	if (tool->name == NULL || tool->name[0] == '\0' || tool->parameters_json == NULL ||
		tool->execute == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "extension",
					"tool requires a name, parameters_json and execute callback");
		return TAU_ERR_INVALID;
	}
	for (i = 0; i < host->tool_count; i++) {
		if (strcmp(host->tools[i]->name, tool->name) == 0) {
			tau_err_set(err, TAU_ERR_INVALID, "extension",
						"duplicate extension tool '%s'", tool->name);
			return TAU_ERR_INVALID;
		}
	}
	slot = (tau_ext_tool_slot *)calloc(1, sizeof(*slot));
	if (slot == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "out of memory creating extension tool");
		return TAU_ERR_NOMEM;
	}
	slot->host = host;
	slot->name = dup_string(tool->name, err);
	slot->description = dup_string(tool->description, err);
	slot->parameters_json = dup_string(tool->parameters_json, err);
	if (slot->name == NULL || slot->description == NULL || slot->parameters_json == NULL) {
		free_tool_slot(slot);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	slot->tool = *tool;
	slot->tool.name = slot->name;
	slot->tool.description = slot->description;
	slot->tool.parameters_json = slot->parameters_json;
	rc = grow_tools(host, err);
	if (rc != TAU_OK) {
		free_tool_slot(slot);
		return rc;
	}
	host->tools[host->tool_count++] = slot;
	return TAU_OK;
}

void tau_extension_host__truncate_tools(tau_extension_host *host, size_t count) {
	if (host == NULL) {
		return;
	}
	if (count > host->tool_count) {
		count = host->tool_count;
	}
	while (host->tool_count > count) {
		free_tool_slot(host->tools[--host->tool_count]);
	}
}

static int grow_handles(tau_extension_host *host, tau_err *err) {
	void **next;
	size_t cap;

	if (host->dl_handle_count < host->dl_handle_cap) {
		return TAU_OK;
	}
	cap = host->dl_handle_cap == 0 ? 4 : host->dl_handle_cap * 2;
	if (cap < host->dl_handle_cap || cap > ((size_t)-1) / sizeof(*next)) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "too many extension libraries");
		return TAU_ERR_NOMEM;
	}
	next = (void **)realloc(host->dl_handles, cap * sizeof(*next));
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "out of memory growing libraries");
		return TAU_ERR_NOMEM;
	}
	host->dl_handles = next;
	host->dl_handle_cap = cap;
	return TAU_OK;
}

int tau_extension_host__track_handle(tau_extension_host *host, void *handle, tau_err *err) {
	int rc = grow_handles(host, err);

	if (rc != TAU_OK) {
		return rc;
	}
	host->dl_handles[host->dl_handle_count++] = handle;
	return TAU_OK;
}

static int grow_shutdowns(tau_extension_host *host, tau_err *err) {
	tau_extension_shutdown_fn *next;
	size_t cap;

	if (host->shutdown_count < host->shutdown_cap) {
		return TAU_OK;
	}
	cap = host->shutdown_cap == 0 ? 4 : host->shutdown_cap * 2;
	if (cap < host->shutdown_cap || cap > ((size_t)-1) / sizeof(*next)) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "too many extension shutdowns");
		return TAU_ERR_NOMEM;
	}
	next = (tau_extension_shutdown_fn *)realloc(host->shutdowns, cap * sizeof(*next));
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "out of memory growing shutdowns");
		return TAU_ERR_NOMEM;
	}
	host->shutdowns = next;
	host->shutdown_cap = cap;
	return TAU_OK;
}

int tau_extension_host__track_shutdown(tau_extension_host *host,
									   tau_extension_shutdown_fn shutdown, tau_err *err) {
	int rc = grow_shutdowns(host, err);

	if (rc != TAU_OK) {
		return rc;
	}
	host->shutdowns[host->shutdown_count++] = shutdown;
	return TAU_OK;
}

void tau_extension_host__untrack_last_shutdown(tau_extension_host *host) {
	if (host != NULL && host->shutdown_count > 0) {
		host->shutdown_count--;
	}
}

static int grow_lua_states(tau_extension_host *host, tau_err *err) {
	void **next;
	size_t cap;

	if (host->lua_count < host->lua_cap) {
		return TAU_OK;
	}
	cap = host->lua_cap == 0 ? 4 : host->lua_cap * 2;
	if (cap < host->lua_cap || cap > ((size_t)-1) / sizeof(*next)) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "too many Lua extensions");
		return TAU_ERR_NOMEM;
	}
	next = (void **)realloc(host->lua_states, cap * sizeof(*next));
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "extension", "out of memory growing Lua extensions");
		return TAU_ERR_NOMEM;
	}
	host->lua_states = next;
	host->lua_cap = cap;
	return TAU_OK;
}

int tau_extension_host__track_lua(tau_extension_host *host, void *state, tau_err *err) {
	int rc = grow_lua_states(host, err);

	if (rc != TAU_OK) {
		return rc;
	}
	host->lua_states[host->lua_count++] = state;
	return TAU_OK;
}

tau_extension_host *tau_extension_host_new(const char *cwd, tau_error *error) {
	tau_extension_host *host;
	tau_err err;

	tau_err_clear(&err);
	if (cwd == NULL) {
		set_public_error(error, TAU_ERR_INVALID, "extension cwd is null");
		return NULL;
	}
	host = (tau_extension_host *)calloc(1, sizeof(*host));
	if (host == NULL) {
		set_public_error(error, TAU_ERR_NOMEM, "out of memory creating extension host");
		return NULL;
	}
	host->cwd = dup_string(cwd, &err);
	if (host->cwd == NULL) {
		tau_extension__set_public_error(error, &err);
		free(host);
		return NULL;
	}
	host->lua_memory_limit = (size_t)TAU_EXTENSION_LUA_DEFAULT_MEMORY_LIMIT;
	host->lua_instruction_limit = TAU_EXTENSION_LUA_DEFAULT_INSTRUCTION_LIMIT;
	return host;
}

void tau_extension_host_free(tau_extension_host *host) {
	size_t i;

	if (host == NULL) {
		return;
	}
	for (i = host->shutdown_count; i > 0; i--) {
		if (host->shutdowns[i - 1] != NULL) {
			host->shutdowns[i - 1]();
		}
	}
	tau_extension__lua_free_all(host);
#if defined(__unix__) || defined(__APPLE__)
	for (i = host->dl_handle_count; i > 0; i--) {
		if (host->dl_handles[i - 1] != NULL) {
			(void)dlclose(host->dl_handles[i - 1]);
		}
	}
#endif
	for (i = 0; i < host->tool_count; i++) {
		free_tool_slot(host->tools[i]);
	}
	for (i = 0; i < host->command_count; i++) {
		free_command_slot(host->commands[i]);
	}
	free(host->tools);
	free(host->commands);
	free(host->dl_handles);
	free(host->shutdowns);
	free(host->lua_states);
	free(host->cwd);
	free(host);
}

tau_status tau_extension_host_load(tau_extension_host *host, tau_extension_init_fn init,
								   tau_extension_shutdown_fn shutdown, tau_error *error) {
	size_t before_tools;
	size_t before_commands;
	tau_err err;
	int rc;

	if (host == NULL || init == NULL) {
		set_public_error(error, TAU_ERR_INVALID, "null extension host or init callback");
		return TAU_STATUS_INVALID;
	}
	before_tools = host->tool_count;
	before_commands = host->command_count;
	rc = init(host, error);
	if (rc != 0) {
		tau_extension_host__truncate_tools(host, before_tools);
		tau_extension_host__truncate_commands(host, before_commands);
		if (error != NULL) {
			if (error->code == TAU_STATUS_OK) {
				error->code = TAU_STATUS_STATE;
			}
			if (error->message[0] == '\0') {
				(void)snprintf(error->message, sizeof(error->message),
							   "extension init failed");
			}
			return error->code;
		}
		return TAU_STATUS_STATE;
	}
	if (shutdown != NULL) {
		tau_err_clear(&err);
		rc = tau_extension_host__track_shutdown(host, shutdown, &err);
		if (rc != TAU_OK) {
			shutdown();
			tau_extension_host__truncate_tools(host, before_tools);
			tau_extension_host__truncate_commands(host, before_commands);
			tau_extension__set_public_error(error, &err);
			return (tau_status)rc;
		}
	}
	return TAU_STATUS_OK;
}

tau_status tau_extension_host_register_tool(tau_extension_host *host,
											const tau_extension_tool *tool,
											tau_error *error) {
	tau_err err;
	int rc;

	tau_err_clear(&err);
	rc = tau_extension_host__register_tool(host, tool, &err);
	if (rc != TAU_OK) {
		tau_extension__set_public_error(error, &err);
		return (tau_status)rc;
	}
	return TAU_STATUS_OK;
}

size_t tau_extension_host_tool_count(const tau_extension_host *host) {
	return host != NULL ? host->tool_count : 0;
}

const tau_extension_tool *tau_extension_host_tool_at(const tau_extension_host *host,
													 size_t index) {
	if (host == NULL || index >= host->tool_count) {
		return NULL;
	}
	return &host->tools[index]->tool;
}

tau_status tau_extension_host_register_command(tau_extension_host *host,
											   const tau_extension_command *command,
											   tau_error *error) {
	tau_err err;
	int rc;

	tau_err_clear(&err);
	rc = tau_extension_host__register_command(host, command, &err);
	if (rc != TAU_OK) {
		tau_extension__set_public_error(error, &err);
		return (tau_status)rc;
	}
	return TAU_STATUS_OK;
}

size_t tau_extension_host_command_count(const tau_extension_host *host) {
	return host != NULL ? host->command_count : 0;
}

const tau_extension_command *tau_extension_host_command_at(const tau_extension_host *host,
														   size_t index) {
	if (host == NULL || index >= host->command_count) {
		return NULL;
	}
	return &host->commands[index]->command;
}

const tau_extension_command *tau_extension_host_find_command(const tau_extension_host *host,
															 const char *name) {
	size_t i;

	if (host == NULL || name == NULL || name[0] == '\0') {
		return NULL;
	}
	for (i = 0; i < host->command_count; i++) {
		if (strcmp(host->commands[i]->name, name) == 0) {
			return &host->commands[i]->command;
		}
	}
	return NULL;
}

const tau_extension_command *tau_extension_host__match_command(
	const tau_extension_host *host, const char *text, const char **args) {
	const char *name;
	const char *space;
	size_t name_len;
	size_t i;

	if (args != NULL) {
		*args = "";
	}
	if (host == NULL || text == NULL || text[0] != '/') {
		return NULL;
	}
	name = text + 1;
	space = strchr(name, ' ');
	name_len = space != NULL ? (size_t)(space - name) : strlen(name);
	if (name_len == 0) {
		return NULL;
	}
	for (i = 0; i < host->command_count; i++) {
		const char *candidate = host->commands[i]->name;

		if (strlen(candidate) == name_len && strncmp(candidate, name, name_len) == 0) {
			if (args != NULL) {
				*args = space != NULL ? space + 1 : "";
			}
			return &host->commands[i]->command;
		}
	}
	return NULL;
}

tau_extension_command_result *tau_extension_host_execute_command(tau_extension_host *host,
																 const char *name,
																 const char *args,
																 tau_error *error) {
	tau_extension_command_result *result;
	tau_extension_context ctx;
	const tau_extension_command *command;
	int rc;

	if (host == NULL || name == NULL || name[0] == '\0') {
		set_public_error(error, TAU_ERR_INVALID, "invalid extension command name");
		return NULL;
	}
	command = tau_extension_host_find_command(host, name);
	if (command == NULL) {
		char message[256];

		(void)snprintf(message, sizeof(message), "unknown extension command '%s'", name);
		set_public_error(error, TAU_ERR_INVALID, message);
		return NULL;
	}
	result = (tau_extension_command_result *)calloc(1, sizeof(*result));
	if (result == NULL) {
		set_public_error(error, TAU_ERR_NOMEM,
						 "out of memory creating extension command result");
		return NULL;
	}
	memset(&ctx, 0, sizeof(ctx));
	ctx.host = host;
	rc = command->execute(&ctx, args != NULL ? args : "", result, command->userdata);
	if (rc != 0 && result->error == NULL) {
		char message[256];
		size_t len;
		tau_err err;
		char *copy;

		(void)snprintf(message, sizeof(message), "extension command '%s' failed", name);
		len = strlen(message);
		tau_err_clear(&err);
		copy = dup_bytes(message, len, &err);
		if (copy == NULL) {
			tau_extension_command_result_free(result);
			tau_extension__set_public_error(error, &err);
			return NULL;
		}
		result->error = copy;
	}
	return result;
}

const char *tau_extension_host_cwd(const tau_extension_host *host) {
	return host != NULL ? host->cwd : NULL;
}

tau_status tau_extension_host_set_lua_limits(tau_extension_host *host,
											 const tau_extension_lua_limits *limits,
											 tau_error *error) {
	uint64_t memory_limit;
	uint64_t instruction_limit;

	if (host == NULL) {
		set_public_error(error, TAU_ERR_INVALID, "extension host is null");
		return TAU_STATUS_INVALID;
	}
	if (limits != NULL && limits->abi_version != TAU_EXTENSION_LUA_LIMITS_ABI_VERSION) {
		tau_err err;

		tau_err_clear(&err);
		tau_err_set(&err, TAU_ERR_INVALID, "extension",
					"Lua limits ABI version %u is not supported (expected %u)",
					(unsigned)limits->abi_version,
					(unsigned)TAU_EXTENSION_LUA_LIMITS_ABI_VERSION);
		tau_extension__set_public_error(error, &err);
		return TAU_STATUS_INVALID;
	}
	memory_limit = limits != NULL ? limits->memory_limit_bytes : 0;
	instruction_limit = limits != NULL ? limits->instruction_limit : 0;
	if (memory_limit == 0) {
		memory_limit = TAU_EXTENSION_LUA_DEFAULT_MEMORY_LIMIT;
	}
#if SIZE_MAX < UINT64_MAX
	if (memory_limit > (uint64_t)SIZE_MAX) {
		set_public_error(error, TAU_ERR_INVALID, "Lua memory limit is too large");
		return TAU_STATUS_INVALID;
	}
#endif
	if (instruction_limit == 0) {
		instruction_limit = TAU_EXTENSION_LUA_DEFAULT_INSTRUCTION_LIMIT;
	}
	host->lua_memory_limit = (size_t)memory_limit;
	host->lua_instruction_limit = instruction_limit;
	return TAU_STATUS_OK;
}

tau_status tau_extension_host_set_ui(tau_extension_host *host, const tau_extension_ui *ui,
									 tau_error *error) {
	if (host == NULL) {
		set_public_error(error, TAU_ERR_INVALID, "extension host is null");
		return TAU_STATUS_INVALID;
	}
	if (ui == NULL) {
		memset(&host->ui, 0, sizeof(host->ui));
		host->has_ui = false;
		return TAU_STATUS_OK;
	}
	if (ui->abi_version != TAU_EXTENSION_UI_ABI_VERSION) {
		tau_err err;

		tau_err_clear(&err);
		tau_err_set(&err, TAU_ERR_INVALID, "extension",
					"UI ABI version %u is not supported (expected %u)",
					(unsigned)ui->abi_version, (unsigned)TAU_EXTENSION_UI_ABI_VERSION);
		tau_extension__set_public_error(error, &err);
		return TAU_STATUS_INVALID;
	}
	if (ui->request == NULL) {
		set_public_error(error, TAU_ERR_INVALID, "UI backend requires a request callback");
		return TAU_STATUS_INVALID;
	}
	host->ui = *ui;
	host->has_ui = true;
	return TAU_STATUS_OK;
}

static bool ui_method_is_dialog(tau_extension_ui_method method) {
	return method == TAU_EXTENSION_UI_SELECT || method == TAU_EXTENSION_UI_CONFIRM ||
		   method == TAU_EXTENSION_UI_INPUT || method == TAU_EXTENSION_UI_EDITOR;
}

bool tau_extension_context_has_ui(const tau_extension_context *ctx) {
	return ctx != NULL && ctx->host != NULL && ctx->host->has_ui &&
		   ctx->host->ui.request != NULL;
}

tau_status tau_extension_context_ui(tau_extension_context *ctx,
									const tau_extension_ui_request *request,
									tau_extension_ui_response *response, tau_error *error) {
	tau_extension_ui_response local;
	tau_status status;

	if (ctx == NULL || ctx->host == NULL || request == NULL) {
		set_public_error(error, TAU_ERR_INVALID, "invalid extension UI request");
		return TAU_STATUS_INVALID;
	}
	if (response == NULL) {
		if (ui_method_is_dialog(request->method)) {
			set_public_error(error, TAU_ERR_INVALID, "dialog UI request requires a response");
			return TAU_STATUS_INVALID;
		}
		response = &local;
	}
	memset(response, 0, sizeof(*response));
	if (!tau_extension_context_has_ui(ctx)) {
		/* Non-interactive modes have no client: cancel dialogs and drop
		 * notifications. */
		response->cancelled = ui_method_is_dialog(request->method);
		return TAU_STATUS_OK;
	}
	status = ctx->host->ui.request(ctx->host->ui.ctx, request, response, error);
	if (status != TAU_STATUS_OK && response->value != NULL) {
		free(response->value);
		response->value = NULL;
	}
	return status;
}

tau_status tau_extension_host_load_c(tau_extension_host *host, const char *path,
									 tau_error *error) {
#if defined(__unix__) || defined(__APPLE__)
	void *handle;
	void *symbol;
	tau_extension_init_fn init = NULL;
	tau_extension_shutdown_fn shutdown = NULL;
	tau_status status;
	tau_err err;

	if (host == NULL || path == NULL || path[0] == '\0') {
		set_public_error(error, TAU_ERR_INVALID, "invalid extension path");
		return TAU_STATUS_INVALID;
	}
	handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	if (handle == NULL) {
		const char *detail = dlerror();
		tau_err_clear(&err);
		tau_err_set(&err, TAU_ERR_IO, "extension", "dlopen %s: %s", path,
					detail != NULL ? detail : "unknown error");
		tau_extension__set_public_error(error, &err);
		return TAU_STATUS_IO;
	}
	symbol = dlsym(handle, "tau_extension_init");
	if (symbol == NULL) {
		tau_err_clear(&err);
		tau_err_set(&err, TAU_ERR_INVALID, "extension",
					"%s does not export tau_extension_init", path);
		tau_extension__set_public_error(error, &err);
		(void)dlclose(handle);
		return TAU_STATUS_INVALID;
	}
	memcpy(&init, &symbol, sizeof(init));
	symbol = dlsym(handle, "tau_extension_shutdown");
	if (symbol != NULL) {
		memcpy(&shutdown, &symbol, sizeof(shutdown));
	}
	{
		size_t before_tools = host->tool_count;
		size_t before_commands = host->command_count;

		status = tau_extension_host_load(host, init, shutdown, error);
		if (status != TAU_STATUS_OK) {
			(void)dlclose(handle);
			return status;
		}
		tau_err_clear(&err);
		if (tau_extension_host__track_handle(host, handle, &err) != TAU_OK) {
			if (shutdown != NULL) {
				shutdown();
				tau_extension_host__untrack_last_shutdown(host);
			}
			tau_extension_host__truncate_tools(host, before_tools);
			tau_extension_host__truncate_commands(host, before_commands);
			(void)dlclose(handle);
			tau_extension__set_public_error(error, &err);
			return TAU_STATUS_NOMEM;
		}
	}
	return TAU_STATUS_OK;
#else
	(void)host;
	(void)path;
	set_public_error(error, TAU_ERR_UNSUPPORTED, "dynamic extension loading is not supported");
	return TAU_STATUS_UNSUPPORTED;
#endif
}

const char *tau_extension_context_cwd(const tau_extension_context *ctx) {
	return ctx != NULL && ctx->host != NULL ? ctx->host->cwd : NULL;
}

bool tau_extension_context_aborted(const tau_extension_context *ctx) {
	return ctx != NULL && ctx->agent != NULL && tau_agent_aborted(ctx->agent);
}

tau_status tau_extension_context_update(tau_extension_context *ctx, const char *text,
										size_t len) {
	if (ctx == NULL || ctx->agent == NULL || ctx->call == NULL ||
		(text == NULL && len != 0)) {
		return TAU_STATUS_INVALID;
	}
	tau_agent_tool_update(ctx->agent, ctx->call, text != NULL ? text : "", len);
	return TAU_STATUS_OK;
}

tau_status tau_extension_result_set_text(tau_extension_result *result, const char *text,
										 size_t len) {
	tau_err err;
	int rc;

	if (result == NULL || result->result == NULL) {
		return TAU_STATUS_INVALID;
	}
	tau_err_clear(&err);
	rc = tau_agent_tool_result_set_text(result->result, text, len, &err);
	return (tau_status)rc;
}

tau_status tau_extension_result_append_text(tau_extension_result *result, const char *text,
											size_t len) {
	tau_err err;
	int rc;

	if (result == NULL || result->result == NULL) {
		return TAU_STATUS_INVALID;
	}
	tau_err_clear(&err);
	rc = tau_agent_tool_result_append_text(result->result, text, len, &err);
	return (tau_status)rc;
}

tau_status tau_extension_result_set_error(tau_extension_result *result, const char *text,
										  size_t len) {
	tau_err err;
	int rc;

	if (result == NULL || result->result == NULL) {
		return TAU_STATUS_INVALID;
	}
	tau_err_clear(&err);
	rc = tau_agent_tool_result_set_error(result->result, text, len, &err);
	return (tau_status)rc;
}

tau_status tau_extension_result_set_details_json(tau_extension_result *result,
												 const char *json) {
	tau_err err;
	int rc;

	if (result == NULL || result->result == NULL) {
		return TAU_STATUS_INVALID;
	}
	tau_err_clear(&err);
	rc = tau_agent_tool_result_set_details(result->result, json, &err);
	return (tau_status)rc;
}

tau_status tau_extension_result_set_terminate(tau_extension_result *result, bool terminate) {
	if (result == NULL || result->result == NULL) {
		return TAU_STATUS_INVALID;
	}
	result->result->terminate = terminate;
	return TAU_STATUS_OK;
}

static int ext_tool_execute(tau_agent *agent, const tau_agent_tool_call *call,
							tau_agent_tool_result *result, void *userdata, tau_err *err) {
	tau_ext_tool_slot *slot = (tau_ext_tool_slot *)userdata;
	tau_extension_context ctx;
	tau_extension_result ext_result;
	int rc;

	if (slot == NULL || slot->tool.execute == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "extension", "invalid extension tool");
		return TAU_ERR_INVALID;
	}
	memset(&ctx, 0, sizeof(ctx));
	ctx.host = slot->host;
	ctx.agent = agent;
	ctx.call = call;
	memset(&ext_result, 0, sizeof(ext_result));
	ext_result.result = result;
	rc = slot->tool.execute(&ctx, call != NULL && call->arguments_json != NULL
									 ? call->arguments_json
									 : "{}",
							&ext_result, slot->tool.userdata);
	if (rc != 0) {
		if (result->text == NULL || result->text_len == 0) {
			(void)tau_agent_tool_result_set_error(result, "extension tool failed", 21, err);
		}
		return TAU_ERR_STATE;
	}
	return TAU_OK;
}

int tau_extension_host_append_agent_tools(tau_extension_host *host, tau_agent_tool *out,
										  size_t cap, size_t *count, tau_err *err) {
	size_t start;
	size_t i;
	size_t j;

	if (host == NULL || out == NULL || count == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "extension", "invalid tool output");
		return TAU_ERR_INVALID;
	}
	if (*count > cap || host->tool_count > cap - *count) {
		tau_err_set(err, TAU_ERR_INVALID, "extension", "not enough room for extension tools");
		return TAU_ERR_INVALID;
	}
	start = *count;
	for (i = 0; i < host->tool_count; i++) {
		tau_ext_tool_slot *slot = host->tools[i];
		tau_agent_tool *tool;

		for (j = 0; j < *count; j++) {
			if (out[j].name != NULL && strcmp(out[j].name, slot->name) == 0) {
				tau_err_set(err, TAU_ERR_INVALID, "extension",
							"extension tool '%s' conflicts with an existing tool",
							slot->name);
				*count = start;
				return TAU_ERR_INVALID;
			}
		}
		tool = &out[(*count)++];
		memset(tool, 0, sizeof(*tool));
		tool->name = slot->name;
		tool->description = slot->description;
		tool->parameters_json = slot->parameters_json;
		tool->execution_mode = TAU_AGENT_TOOL_EXEC_INHERIT;
		tool->execute = ext_tool_execute;
		tool->userdata = slot;
	}
	return TAU_OK;
}
