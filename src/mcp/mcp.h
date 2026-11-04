#ifndef TAU_MCP_MCP_H
#define TAU_MCP_MCP_H

#include <stdbool.h>
#include <stddef.h>

#include "agent/types.h"
#include "core/err.h"

/*
 * Minimal MCP client for the non-interactive coding agent.
 *
 * Servers come from <agent_dir>/mcp.json and, when the project is trusted,
 * <cwd>/.pi/mcp.json. A project entry replaces a user entry with the same name;
 * fields it omits keep the user value, matching pi's shallow merge. stdio and
 * streamable HTTP transports are supported. tau has no codemode or tool_search,
 * so every exposed tool is direct unless its exposure is "hidden".
 */

typedef struct tau_mcp_manager tau_mcp_manager;

typedef void (*tau_mcp_warn_fn)(const char *message, void *ctx);

/* Load the user file and, when trusted, the project file. */
int tau_mcp_manager_load(const char *cwd, const char *agent_dir, bool project_trusted,
						 bool disabled, tau_mcp_warn_fn warn, void *warn_ctx,
						 tau_mcp_manager **out, tau_err *err);

/* Load one explicit mcp.json file. Useful for the embedded API. */
int tau_mcp_manager_load_file(const char *cwd, const char *path, tau_mcp_warn_fn warn,
							  void *warn_ctx, tau_mcp_manager **out, tau_err *err);

/* Number of agent tools append_agent_tools() can add. */
size_t tau_mcp_manager_tool_count(const tau_mcp_manager *manager);

/*
 * Append the connected MCP tools and, when any server exposes resources, the
 * three resource tools. The manager must outlive every agent that borrows these
 * tools.
 */
int tau_mcp_manager_append_agent_tools(tau_mcp_manager *manager, tau_agent_tool *out,
									   size_t cap, size_t *count, tau_err *err);

void tau_mcp_manager_free(tau_mcp_manager *manager);

#endif
