#ifndef TAU_EXTENSION_H
#define TAU_EXTENSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tau/client.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * C/Lua extension ABI.
 *
 * Extensions register tools through tau_extension_host_register_tool() from
 * their init callback. The host copies names, descriptions and schemas, so the
 * extension only has to keep tool userdata alive until the host is freed.
 *
 * A shared C extension exports:
 *
 *   int tau_extension_init(tau_extension_host *host, tau_error *error);
 *   void tau_extension_shutdown(void); // optional
 *
 * Tool callbacks run synchronously on the agent thread. They may call
 * tau_extension_context_update() and the result setters, but must not call
 * agent or host lifecycle functions recursively.
 */

#define TAU_EXTENSION_ABI_VERSION 1u

typedef struct tau_extension_host tau_extension_host;
typedef struct tau_extension_context tau_extension_context;
typedef struct tau_extension_result tau_extension_result;

typedef int (*tau_extension_init_fn)(tau_extension_host *host, tau_error *error);
typedef void (*tau_extension_shutdown_fn)(void);

typedef struct tau_extension_tool {
	uint32_t abi_version;
	const char *name;
	const char *description;
	/* JSON schema for the tool arguments. Required. */
	const char *parameters_json;
	/*
	 * Return 0 on success. On failure return nonzero and set an error through
	 * tau_extension_result_set_error().
	 */
	int (*execute)(tau_extension_context *ctx, const char *arguments_json,
				   tau_extension_result *result, void *userdata);
	void *userdata;
} tau_extension_tool;

/* Create a host. cwd is copied and exposed to extension tools. */
tau_extension_host *tau_extension_host_new(const char *cwd, tau_error *error);
/* Free the agent before the host; extension tools borrow host state. */
void tau_extension_host_free(tau_extension_host *host);

/*
 * Load a statically linked C extension. init may register tools. shutdown is
 * called once from tau_extension_host_free(), in reverse load order.
 */
tau_status tau_extension_host_load(tau_extension_host *host, tau_extension_init_fn init,
								   tau_extension_shutdown_fn shutdown, tau_error *error);

/*
 * Load a shared object exporting tau_extension_init(). Returns
 * TAU_STATUS_UNSUPPORTED on platforms without dlopen.
 */
tau_status tau_extension_host_load_c(tau_extension_host *host, const char *path,
									 tau_error *error);

/*
 * Load a Lua 5.4 extension. The script returns a table:
 *
 *   return {
 *     name = "example",
 *     version = "1.0",
 *     tools = {
 *       {
 *         name = "echo",
 *         description = "Echo arguments",
 *         parameters = [[{"type":"object"}]],
 *         execute = function(args)
 *           return { text = args.arguments_json }
 *         end,
 *       },
 *     },
 *   }
 *
 * execute receives one table with arguments_json and cwd. It may return a
 * string or a table with text, error, details_json and terminate fields.
 * Returns TAU_STATUS_UNSUPPORTED when tau was built without Lua 5.4.
 */
tau_status tau_extension_host_load_lua(tau_extension_host *host, const char *path,
									   tau_error *error);

tau_status tau_extension_host_register_tool(tau_extension_host *host,
											const tau_extension_tool *tool,
											tau_error *error);

size_t tau_extension_host_tool_count(const tau_extension_host *host);
const tau_extension_tool *tau_extension_host_tool_at(const tau_extension_host *host,
													 size_t index);
const char *tau_extension_host_cwd(const tau_extension_host *host);

const char *tau_extension_context_cwd(const tau_extension_context *ctx);
bool tau_extension_context_aborted(const tau_extension_context *ctx);

/* Emit a tool_execution_update event. Only valid while a tool is executing. */
tau_status tau_extension_context_update(tau_extension_context *ctx, const char *text,
										size_t len);

tau_status tau_extension_result_set_text(tau_extension_result *result, const char *text,
										 size_t len);
tau_status tau_extension_result_append_text(tau_extension_result *result, const char *text,
											size_t len);
tau_status tau_extension_result_set_error(tau_extension_result *result, const char *text,
										  size_t len);
tau_status tau_extension_result_set_details_json(tau_extension_result *result,
												 const char *json);
tau_status tau_extension_result_set_terminate(tau_extension_result *result, bool terminate);

#ifdef __cplusplus
}
#endif

#endif
