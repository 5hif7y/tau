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
 * Extensions register tools and commands through the host from their init
 * callback. The host copies names, descriptions and schemas, so the extension
 * only has to keep userdata alive until the host is freed.
 *
 * A shared C extension exports:
 *
 *   int tau_extension_init(tau_extension_host *host, tau_error *error);
 *   void tau_extension_shutdown(void); // optional
 *
 * Tool callbacks run synchronously on the agent thread. They may call
 * tau_extension_context_update() and the result setters, but must not call
 * agent or host lifecycle functions recursively.
 *
 * Command callbacks run synchronously from a prompt that starts with
 * "/<name>". They receive a context with cwd and UI access. A command can
 * return an optional prompt string; non-interactive frontends then run that
 * prompt through the agent. Commands cannot call
 * tau_extension_context_update(), and tau_extension_context_aborted() is
 * always false.
 */

#define TAU_EXTENSION_ABI_VERSION 1u

typedef struct tau_extension_host tau_extension_host;
typedef struct tau_extension_context tau_extension_context;
typedef struct tau_extension_result tau_extension_result;

typedef int (*tau_extension_init_fn)(tau_extension_host *host, tau_error *error);
typedef void (*tau_extension_shutdown_fn)(void);

/*
 * Extension UI requests. The host does not provide a terminal UI itself: the
 * embedding application installs a backend with tau_extension_host_set_ui().
 * RPC mode installs a backend that emits extension_ui_request events; print and
 * JSON modes leave the backend unset, so dialogs return cancelled and
 * notifications are no-ops.
 *
 * Dialog methods (SELECT, CONFIRM, INPUT, EDITOR) set response->cancelled when
 * no answer is available. A successful SELECT/INPUT/EDITOR response stores a
 * malloc()ed string in response->value; the caller owns it and must free() it.
 */
typedef enum {
	TAU_EXTENSION_UI_SELECT = 1,
	TAU_EXTENSION_UI_CONFIRM,
	TAU_EXTENSION_UI_INPUT,
	TAU_EXTENSION_UI_EDITOR,
	TAU_EXTENSION_UI_NOTIFY,
	TAU_EXTENSION_UI_SET_STATUS,
	TAU_EXTENSION_UI_SET_WIDGET,
	TAU_EXTENSION_UI_SET_TITLE,
	TAU_EXTENSION_UI_SET_EDITOR_TEXT
} tau_extension_ui_method;

typedef enum {
	TAU_EXTENSION_UI_INFO = 0,
	TAU_EXTENSION_UI_WARNING,
	TAU_EXTENSION_UI_ERROR
} tau_extension_ui_level;

typedef struct {
	tau_extension_ui_method method;

	/* Dialog titles and messages. */
	const char *title;
	const char *message;
	const char *placeholder;
	const char *prefill;

	/* SELECT choices. Borrowed for the duration of the request. */
	const char *const *options;
	size_t option_count;

	/* 0 means no timeout. */
	uint32_t timeout_ms;

	/* SET_STATUS, SET_WIDGET and SET_TITLE keys/text. */
	const char *key;
	const char *text;

	/* SET_WIDGET lines. Borrowed for the duration of the request. */
	const char *const *lines;
	size_t line_count;
	bool above_editor;

	/* NOTIFY severity. */
	tau_extension_ui_level level;
} tau_extension_ui_request;

typedef struct {
	bool cancelled;
	bool confirmed;
	/* malloc()ed by the backend; the caller must free(). */
	char *value;
} tau_extension_ui_response;

#define TAU_EXTENSION_UI_ABI_VERSION 1u

typedef struct tau_extension_ui {
	uint32_t abi_version;
	void *ctx;
	/*
	 * Handle one UI request. Dialog responses set value/confirmed/cancelled;
	 * fire-and-forget methods may leave the response zeroed. Return TAU_OK on
	 * success. The backend must not retain request pointers after returning.
	 */
	tau_status (*request)(void *ctx, const tau_extension_ui_request *request,
						  tau_extension_ui_response *response, tau_error *error);
} tau_extension_ui;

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

typedef struct tau_extension_command_result tau_extension_command_result;

/*
 * Command handler. args is the text after "/name" (without the separating
 * space) and is never NULL. Return 0 on success. On failure return nonzero and
 * set an error through tau_extension_command_result_set_error().
 */
typedef int (*tau_extension_command_fn)(tau_extension_context *ctx, const char *args,
										tau_extension_command_result *result,
										void *userdata);

typedef struct tau_extension_command {
	uint32_t abi_version;
	const char *name;
	const char *description;
	tau_extension_command_fn execute;
	void *userdata;
} tau_extension_command;

/* Create a host. cwd is copied and exposed to extension tools and commands. */
tau_extension_host *tau_extension_host_new(const char *cwd, tau_error *error);
/* Free the agent before the host; extension tools borrow host state. */
void tau_extension_host_free(tau_extension_host *host);

/*
 * Load a statically linked C extension. init may register tools and commands.
 * shutdown is called once from tau_extension_host_free(), in reverse load
 * order.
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
 * Lua extension quotas. They apply to each Lua state created after
 * tau_extension_host_set_lua_limits(); states that are already loaded keep the
 * limits they were created with.
 *
 * memory_limit_bytes covers the Lua heap (including the standard libraries and
 * every allocation made by the script). instruction_limit is a per-callback
 * VM instruction budget used for loading the script and for each tool/command
 * call. Zero selects the corresponding default. CPU checks run every 1000 VM
 * instructions, so the instruction quota can overshoot by less than one step.
 */
#define TAU_EXTENSION_LUA_LIMITS_ABI_VERSION 1u
#define TAU_EXTENSION_LUA_DEFAULT_MEMORY_LIMIT (UINT64_C(64) * 1024 * 1024)
#define TAU_EXTENSION_LUA_DEFAULT_INSTRUCTION_LIMIT (UINT64_C(50) * 1000 * 1000)

typedef struct {
	uint32_t abi_version;
	uint64_t memory_limit_bytes;
	uint64_t instruction_limit;
} tau_extension_lua_limits;

/*
 * Set quotas for Lua extensions loaded afterwards. Passing NULL resets the
 * defaults. Returns TAU_STATUS_INVALID for an unsupported ABI version or a
 * memory limit that cannot be represented by size_t.
 */
tau_status tau_extension_host_set_lua_limits(tau_extension_host *host,
											 const tau_extension_lua_limits *limits,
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
 *     commands = {
 *       {
 *         name = "echo",
 *         description = "Echo command arguments",
 *         execute = function(args)
 *           return { prompt = args.arguments }
 *         end,
 *       },
 *     },
 *   }
 *
 * Tool execute receives one table with arguments_json, cwd and ui. It may
 * return a string or a table with text, error, details_json and terminate
 * fields.
 *
 * Command execute receives a table with arguments, cwd and ui. It may return
 * nil, a string (used as the prompt), or a table with prompt and error fields.
 * Both tools and commands are optional, but an extension must define at least
 * one. Returns TAU_STATUS_UNSUPPORTED when tau was built without Lua 5.4.
 *
 * The Lua sandbox removes io, os, package, debug, coroutine, dofile, loadfile,
 * load and require, and removes string.dump. print writes to stderr so it
 * cannot corrupt JSONL/stdout protocols. Memory and instruction quotas are
 * enforced during loading and during every callback.
 */
tau_status tau_extension_host_load_lua(tau_extension_host *host, const char *path,
									   tau_error *error);

tau_status tau_extension_host_register_tool(tau_extension_host *host,
											const tau_extension_tool *tool,
											tau_error *error);

size_t tau_extension_host_tool_count(const tau_extension_host *host);
const tau_extension_tool *tau_extension_host_tool_at(const tau_extension_host *host,
													 size_t index);

/*
 * Register a command. Duplicate base names are disambiguated in registration
 * order: the first command keeps "name", later ones become "name:2",
 * "name:3", ... and any resulting collision keeps adding suffixes. The name
 * returned by tau_extension_host_command_at() is the invocation name.
 */
tau_status tau_extension_host_register_command(tau_extension_host *host,
											   const tau_extension_command *command,
											   tau_error *error);
size_t tau_extension_host_command_count(const tau_extension_host *host);
const tau_extension_command *tau_extension_host_command_at(const tau_extension_host *host,
														   size_t index);
/* Find by invocation name (without the leading slash). */
const tau_extension_command *tau_extension_host_find_command(const tau_extension_host *host,
															 const char *name);

/*
 * Execute a registered command by invocation name. Returns an owned result even
 * when the handler reports an error through result; returns NULL on invalid
 * arguments or if the command is not found. Free with
 * tau_extension_command_result_free().
 */
tau_extension_command_result *tau_extension_host_execute_command(tau_extension_host *host,
																 const char *name,
																 const char *args,
																 tau_error *error);

void tau_extension_command_result_free(tau_extension_command_result *result);
/* Optional prompt to run through the agent; NULL when no turn is requested. */
const char *tau_extension_command_result_prompt(const tau_extension_command_result *result);
/* Handler error, or NULL on success. */
const char *tau_extension_command_result_error(const tau_extension_command_result *result);
tau_status tau_extension_command_result_set_prompt(tau_extension_command_result *result,
												   const char *prompt, size_t len);
tau_status tau_extension_command_result_set_error(tau_extension_command_result *result,
												  const char *error, size_t len);

const char *tau_extension_host_cwd(const tau_extension_host *host);

/*
 * Install or clear the UI backend. The host copies the struct but borrows ctx.
 * The backend must remain valid until it is replaced or the host is freed.
 */
tau_status tau_extension_host_set_ui(tau_extension_host *host, const tau_extension_ui *ui,
									 tau_error *error);

const char *tau_extension_context_cwd(const tau_extension_context *ctx);
bool tau_extension_context_aborted(const tau_extension_context *ctx);
/* True when a UI backend is installed. */
bool tau_extension_context_has_ui(const tau_extension_context *ctx);

/*
 * Send one UI request. Without a backend, dialogs return TAU_STATUS_OK with
 * response->cancelled set and fire-and-forget methods are no-ops. response may
 * be NULL for fire-and-forget methods.
 */
tau_status tau_extension_context_ui(tau_extension_context *ctx,
									const tau_extension_ui_request *request,
									tau_extension_ui_response *response, tau_error *error);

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
