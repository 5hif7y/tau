#ifndef TAU_EXT_EXTENSION_H
#define TAU_EXT_EXTENSION_H

#include <stddef.h>

#include "agent/types.h"
#include "core/err.h"
#include "tau/extension.h"

typedef struct tau_ext_tool_slot {
	tau_extension_tool tool;
	char *name;
	char *description;
	char *parameters_json;
	struct tau_extension_host *host;
} tau_ext_tool_slot;

typedef struct tau_ext_command_slot {
	tau_extension_command command;
	char *base_name;
	char *name;
	char *description;
	struct tau_extension_host *host;
} tau_ext_command_slot;

struct tau_extension_host {
	char *cwd;
	tau_ext_tool_slot **tools;
	size_t tool_count;
	size_t tool_cap;
	tau_ext_command_slot **commands;
	size_t command_count;
	size_t command_cap;
	void **dl_handles;
	size_t dl_handle_count;
	size_t dl_handle_cap;
	tau_extension_shutdown_fn *shutdowns;
	size_t shutdown_count;
	size_t shutdown_cap;
	void **lua_states;
	size_t lua_count;
	size_t lua_cap;
	size_t lua_memory_limit;
	uint64_t lua_instruction_limit;
	tau_extension_ui ui;
	bool has_ui;
};

/* Internal helpers shared by the C and Lua loaders. */
int tau_extension_host__register_tool(tau_extension_host *host,
									  const tau_extension_tool *tool, tau_err *err);
void tau_extension_host__truncate_tools(tau_extension_host *host, size_t count);
int tau_extension_host__register_command(tau_extension_host *host,
										 const tau_extension_command *command, tau_err *err);
void tau_extension_host__truncate_commands(tau_extension_host *host, size_t count);
/*
 * Match a prompt beginning with "/<command>" and return the command plus the
 * argument text (never NULL). Returns NULL when text is not a command prompt or
 * the name is unknown.
 */
const tau_extension_command *tau_extension_host__match_command(
	const tau_extension_host *host, const char *text, const char **args);
int tau_extension_host__track_handle(tau_extension_host *host, void *handle, tau_err *err);
int tau_extension_host__track_shutdown(tau_extension_host *host,
									   tau_extension_shutdown_fn shutdown, tau_err *err);
void tau_extension_host__untrack_last_shutdown(tau_extension_host *host);
int tau_extension_host__track_lua(tau_extension_host *host, void *state, tau_err *err);
void tau_extension__lua_free_all(tau_extension_host *host);
void tau_extension__set_public_error(tau_error *error, const tau_err *err);

/*
 * Convert registered extension tools into agent tools. The host must outlive
 * the agent. Appends at *count and increments it.
 */
int tau_extension_host_append_agent_tools(tau_extension_host *host, tau_agent_tool *out,
										  size_t cap, size_t *count, tau_err *err);

#endif
