#include "ext/extension.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef TAU_HAVE_LUA

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#if LUA_VERSION_NUM < 504
#error "tau requires Lua 5.4 or newer"
#endif

typedef struct tau_lua_extension tau_lua_extension;

typedef struct {
	lua_State *L;
	int function_ref;
	tau_extension_host *host;
	tau_lua_extension *extension;
} tau_lua_tool;

typedef struct {
	lua_State *L;
	int function_ref;
	tau_extension_host *host;
	tau_lua_extension *extension;
} tau_lua_command;

struct tau_lua_extension {
	lua_State *L;
	tau_lua_tool *tools;
	size_t tool_count;
	tau_lua_command *commands;
	size_t command_count;
	size_t memory_limit;
	size_t memory_used;
	uint64_t instruction_limit;
	uint64_t instructions_remaining;
	uint64_t instruction_step;
	bool memory_enforced;
	bool memory_limit_hit;
	bool instruction_limit_hit;
};

static char lua_quota_error_key;

static bool lua_quota_error(lua_State *L) {
	return lua_islightuserdata(L, -1) &&
		   lua_touserdata(L, -1) == (void *)&lua_quota_error_key;
}

static bool lua_quota_message(const tau_lua_extension *extension, char *message,
							  size_t message_size) {
	if (extension == NULL || message == NULL || message_size == 0) {
		return false;
	}
	if (extension->instruction_limit_hit) {
		(void)snprintf(message, message_size,
					   "Lua instruction quota exceeded (%llu instructions)",
					   (unsigned long long)extension->instruction_limit);
		return true;
	}
	if (extension->memory_limit_hit) {
		(void)snprintf(message, message_size, "Lua memory quota exceeded (%zu bytes)",
					   extension->memory_limit);
		return true;
	}
	return false;
}

static void lua_error_message(tau_error *error, lua_State *L, const char *prefix) {
	const char *detail = lua_tostring(L, -1);

	if (error != NULL) {
		error->code = TAU_STATUS_STATE;
		(void)snprintf(error->message, sizeof(error->message), "%s: %s", prefix,
					   detail != NULL ? detail : "unknown Lua error");
	}
}

static void lua_execution_error(tau_error *error, const tau_lua_extension *extension,
								lua_State *L, const char *prefix) {
	char quota[160];

	if (lua_quota_message(extension, quota, sizeof(quota))) {
		if (error != NULL) {
			error->code = TAU_STATUS_STATE;
			(void)snprintf(error->message, sizeof(error->message), "%s: %s", prefix, quota);
		}
		return;
	}
	lua_error_message(error, L, prefix);
}

static void *lua_allocator(void *userdata, void *pointer, size_t old_size, size_t new_size) {
	tau_lua_extension *extension = (tau_lua_extension *)userdata;
	size_t base;
	void *next;

	if (extension == NULL) {
		return NULL;
	}
	base = extension->memory_used >= old_size ? extension->memory_used - old_size : 0;
	if (new_size == 0) {
		free(pointer);
		extension->memory_used = base;
		return NULL;
	}
	if (extension->memory_enforced &&
		(base > extension->memory_limit || new_size > extension->memory_limit - base)) {
		extension->memory_limit_hit = true;
		return NULL;
	}
	next = realloc(pointer, new_size);
	if (next == NULL) {
		return NULL;
	}
	extension->memory_used = base + new_size;
	return next;
}

static void lua_instruction_hook(lua_State *L, lua_Debug *debug) {
	tau_lua_extension *extension;
	void *userdata = NULL;

	(void)debug;
	(void)lua_getallocf(L, &userdata);
	extension = (tau_lua_extension *)userdata;
	if (extension == NULL) {
		return;
	}
	if (extension->instructions_remaining == 0) {
		lua_pushlightuserdata(L, &lua_quota_error_key);
		(void)lua_error(L);
	}
	if (extension->instructions_remaining <= extension->instruction_step) {
		extension->instructions_remaining = 0;
		extension->instruction_limit_hit = true;
		/* Once exhausted, check every instruction so pcall cannot keep going. */
		lua_sethook(L, lua_instruction_hook, LUA_MASKCOUNT, 1);
		lua_pushlightuserdata(L, &lua_quota_error_key);
		(void)lua_error(L);
	}
	extension->instructions_remaining -= extension->instruction_step;
}

static void lua_quota_begin(tau_lua_extension *extension) {
	if (extension == NULL || extension->L == NULL) {
		return;
	}
	extension->instructions_remaining = extension->instruction_limit;
	extension->instruction_step =
		extension->instruction_limit < 1000 ? extension->instruction_limit : 1000;
	if (extension->instruction_step == 0) {
		extension->instruction_step = 1;
	}
	extension->instruction_limit_hit = false;
	extension->memory_limit_hit = false;
	lua_sethook(extension->L, lua_instruction_hook, LUA_MASKCOUNT,
				(int)extension->instruction_step);
}

static void lua_quota_end(tau_lua_extension *extension) {
	if (extension == NULL || extension->L == NULL) {
		return;
	}
	lua_sethook(extension->L, NULL, 0, 0);
	extension->instructions_remaining = 0;
}

static int lua_safe_print(lua_State *L) {
	int count = lua_gettop(L);
	int i;

	for (i = 1; i <= count; i++) {
		size_t len = 0;
		const char *text;

		if (i > 1) {
			(void)fputc('\t', stderr);
		}
		text = luaL_tolstring(L, i, &len);
		if (len != 0) {
			(void)fwrite(text, 1, len, stderr);
		}
		lua_pop(L, 1);
	}
	(void)fputc('\n', stderr);
	(void)fflush(stderr);
	return 0;
}

/*
 * pcall/xpcall wrappers make the CPU quota non-catchable: quota errors are
 * rethrown instead of being exposed to the script. Memory and ordinary Lua
 * errors keep normal pcall semantics.
 */
static int lua_safe_pcall(lua_State *L) {
	int arguments = lua_gettop(L);
	int status;

	if (arguments < 1) {
		return luaL_error(L, "pcall expects a function");
	}
	luaL_checktype(L, 1, LUA_TFUNCTION);
	status = lua_pcall(L, arguments - 1, LUA_MULTRET, 0);
	if (status == LUA_OK) {
		lua_pushboolean(L, 1);
		lua_insert(L, 1);
		return lua_gettop(L);
	}
	if (lua_quota_error(L)) {
		return lua_error(L);
	}
	lua_pushboolean(L, 0);
	lua_insert(L, -2);
	return 2;
}

static int lua_xpcall_handler(lua_State *L) {
	if (lua_quota_error(L)) {
		return lua_error(L);
	}
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_pushvalue(L, 1);
	lua_call(L, 1, 1);
	return 1;
}

static int lua_safe_xpcall(lua_State *L) {
	int arguments = lua_gettop(L);
	int status;

	if (arguments < 2) {
		return luaL_error(L, "xpcall expects a function and a message handler");
	}
	luaL_checktype(L, 1, LUA_TFUNCTION);
	luaL_checktype(L, 2, LUA_TFUNCTION);
	lua_pushvalue(L, 2);
	lua_pushcclosure(L, lua_xpcall_handler, 1);
	lua_remove(L, 2);
	lua_insert(L, 1);
	status = lua_pcall(L, arguments - 2, LUA_MULTRET, 1);
	lua_remove(L, 1);
	if (status == LUA_OK) {
		lua_pushboolean(L, 1);
		lua_insert(L, 1);
		return lua_gettop(L);
	}
	if (lua_quota_error(L)) {
		return lua_error(L);
	}
	lua_pushboolean(L, 0);
	lua_insert(L, -2);
	return 2;
}

static void sandbox_globals(lua_State *L) {
	static const char *const removed[] = {
		"io",	  "os",	   "package", "debug",	  "dofile", "loadfile",
		"require", "load", "coroutine",
	};

	for (size_t i = 0; i < sizeof(removed) / sizeof(removed[0]); i++) {
		lua_pushnil(L);
		lua_setglobal(L, removed[i]);
	}
	lua_getglobal(L, "string");
	if (lua_istable(L, -1)) {
		lua_pushnil(L);
		lua_setfield(L, -2, "dump");
	}
	lua_pop(L, 1);
	lua_pushcfunction(L, lua_safe_print);
	lua_setglobal(L, "print");
	lua_pushcfunction(L, lua_safe_pcall);
	lua_setglobal(L, "pcall");
	lua_pushcfunction(L, lua_safe_xpcall);
	lua_setglobal(L, "xpcall");
}

static int lua_open_sandbox(lua_State *L) {
	luaL_openlibs(L);
	sandbox_globals(L);
	return 0;
}

static int lua_load_extension_file(lua_State *L) {
	const char *path = lua_tostring(L, 1);
	int status = luaL_loadfile(L, path);

	if (status != LUA_OK) {
		return lua_error(L);
	}
	return 1;
}

/*
 * The current callback context is stored in the Lua registry only while a tool
 * or command executes. UI closures are created per call, so a stored closure
 * cannot use a stale stack pointer after the callback returns.
 */
static const char lua_ui_ctx_key;

static tau_extension_context *lua_ui_ctx(lua_State *L) {
	tau_extension_context *ctx;

	lua_rawgetp(L, LUA_REGISTRYINDEX, &lua_ui_ctx_key);
	ctx = (tau_extension_context *)lua_touserdata(L, -1);
	lua_pop(L, 1);
	if (ctx == NULL) {
		luaL_error(L, "ui is only available while an extension callback is executing");
	}
	return ctx;
}

static tau_status lua_ui_send(tau_extension_context *ctx,
							  const tau_extension_ui_request *request,
							  tau_extension_ui_response *response, tau_error *error) {
	memset(error, 0, sizeof(*error));
	return tau_extension_context_ui(ctx, request, response, error);
}

static int lua_ui_fail(lua_State *L, tau_status status, const tau_error *error) {
	if (status == TAU_STATUS_OK) {
		return 0;
	}
	return luaL_error(L, "ui request failed: %s",
					  error != NULL && error->message[0] != '\0' ? error->message
																 : "unknown error");
}

static uint32_t lua_ui_timeout(lua_State *L, int index) {
	lua_Integer value;

	if (lua_isnoneornil(L, index)) {
		return 0;
	}
	value = luaL_checkinteger(L, index);
	if (value < 0 || value > (lua_Integer)UINT32_MAX) {
		luaL_error(L, "ui timeout must be between 0 and %u", (unsigned)UINT32_MAX);
	}
	return (uint32_t)value;
}

static int lua_ui_select(lua_State *L) {
	tau_extension_context *ctx = lua_ui_ctx(L);
	tau_extension_ui_request request;
	tau_extension_ui_response response;
	tau_error error;
	tau_status status;
	const char *title = luaL_checkstring(L, 1);
	const char **options = NULL;
	uint32_t timeout;
	size_t count;
	size_t i;

	luaL_checktype(L, 2, LUA_TTABLE);
	timeout = lua_ui_timeout(L, 3);
	count = lua_rawlen(L, 2);
	if (count != 0) {
		options = (const char **)calloc(count, sizeof(*options));
		if (options == NULL) {
			return luaL_error(L, "out of memory reading ui.select options");
		}
	}
	for (i = 0; i < count; i++) {
		lua_rawgeti(L, 2, (lua_Integer)(i + 1));
		if (!lua_isstring(L, -1)) {
			free(options);
			return luaL_error(L, "ui.select options must be strings");
		}
		options[i] = lua_tostring(L, -1);
		lua_pop(L, 1);
	}
	memset(&request, 0, sizeof(request));
	request.method = TAU_EXTENSION_UI_SELECT;
	request.title = title;
	request.options = options;
	request.option_count = count;
	request.timeout_ms = timeout;
	memset(&response, 0, sizeof(response));
	status = lua_ui_send(ctx, &request, &response, &error);
	free(options);
	if (status != TAU_STATUS_OK) {
		free(response.value);
		return lua_ui_fail(L, status, &error);
	}
	if (response.cancelled || response.value == NULL) {
		free(response.value);
		lua_pushnil(L);
	} else {
		lua_pushstring(L, response.value);
		free(response.value);
	}
	return 1;
}

static int lua_ui_confirm(lua_State *L) {
	tau_extension_context *ctx = lua_ui_ctx(L);
	tau_extension_ui_request request;
	tau_extension_ui_response response;
	tau_error error;
	tau_status status;
	const char *title = luaL_checkstring(L, 1);
	const char *message = luaL_checkstring(L, 2);

	memset(&request, 0, sizeof(request));
	request.method = TAU_EXTENSION_UI_CONFIRM;
	request.title = title;
	request.message = message;
	request.timeout_ms = lua_ui_timeout(L, 3);
	memset(&response, 0, sizeof(response));
	status = lua_ui_send(ctx, &request, &response, &error);
	free(response.value);
	if (status != TAU_STATUS_OK) {
		return lua_ui_fail(L, status, &error);
	}
	lua_pushboolean(L, !response.cancelled && response.confirmed);
	return 1;
}

static int lua_ui_input(lua_State *L) {
	tau_extension_context *ctx = lua_ui_ctx(L);
	tau_extension_ui_request request;
	tau_extension_ui_response response;
	tau_error error;
	tau_status status;
	const char *title = luaL_checkstring(L, 1);
	const char *placeholder = luaL_optstring(L, 2, NULL);

	memset(&request, 0, sizeof(request));
	request.method = TAU_EXTENSION_UI_INPUT;
	request.title = title;
	request.placeholder = placeholder;
	request.timeout_ms = lua_ui_timeout(L, 3);
	memset(&response, 0, sizeof(response));
	status = lua_ui_send(ctx, &request, &response, &error);
	if (status != TAU_STATUS_OK) {
		free(response.value);
		return lua_ui_fail(L, status, &error);
	}
	if (response.cancelled || response.value == NULL) {
		free(response.value);
		lua_pushnil(L);
	} else {
		lua_pushstring(L, response.value);
		free(response.value);
	}
	return 1;
}

static int lua_ui_editor(lua_State *L) {
	tau_extension_context *ctx = lua_ui_ctx(L);
	tau_extension_ui_request request;
	tau_extension_ui_response response;
	tau_error error;
	tau_status status;
	const char *title = luaL_checkstring(L, 1);
	const char *prefill = luaL_optstring(L, 2, NULL);

	memset(&request, 0, sizeof(request));
	request.method = TAU_EXTENSION_UI_EDITOR;
	request.title = title;
	request.prefill = prefill;
	memset(&response, 0, sizeof(response));
	status = lua_ui_send(ctx, &request, &response, &error);
	if (status != TAU_STATUS_OK) {
		free(response.value);
		return lua_ui_fail(L, status, &error);
	}
	if (response.cancelled || response.value == NULL) {
		free(response.value);
		lua_pushnil(L);
	} else {
		lua_pushstring(L, response.value);
		free(response.value);
	}
	return 1;
}

static int lua_ui_notify(lua_State *L) {
	tau_extension_context *ctx = lua_ui_ctx(L);
	tau_extension_ui_request request;
	tau_extension_ui_response response;
	tau_error error;
	tau_status status;
	const char *message = luaL_checkstring(L, 1);
	const char *level = luaL_optstring(L, 2, "info");

	memset(&request, 0, sizeof(request));
	request.method = TAU_EXTENSION_UI_NOTIFY;
	request.message = message;
	if (strcmp(level, "warning") == 0) {
		request.level = TAU_EXTENSION_UI_WARNING;
	} else if (strcmp(level, "error") == 0) {
		request.level = TAU_EXTENSION_UI_ERROR;
	} else if (strcmp(level, "info") != 0) {
		return luaL_error(L, "ui.notify level must be info, warning or error");
	}
	memset(&response, 0, sizeof(response));
	status = lua_ui_send(ctx, &request, &response, &error);
	free(response.value);
	if (status != TAU_STATUS_OK) {
		return lua_ui_fail(L, status, &error);
	}
	lua_pushboolean(L, 1);
	return 1;
}

static int lua_ui_set_status(lua_State *L) {
	tau_extension_context *ctx = lua_ui_ctx(L);
	tau_extension_ui_request request;
	tau_extension_ui_response response;
	tau_error error;
	tau_status status;
	const char *key = luaL_checkstring(L, 1);
	const char *text = NULL;

	if (!lua_isnoneornil(L, 2)) {
		text = luaL_checkstring(L, 2);
	}
	memset(&request, 0, sizeof(request));
	request.method = TAU_EXTENSION_UI_SET_STATUS;
	request.key = key;
	request.text = text;
	memset(&response, 0, sizeof(response));
	status = lua_ui_send(ctx, &request, &response, &error);
	free(response.value);
	if (status != TAU_STATUS_OK) {
		return lua_ui_fail(L, status, &error);
	}
	lua_pushboolean(L, 1);
	return 1;
}

static int lua_ui_set_widget(lua_State *L) {
	tau_extension_context *ctx = lua_ui_ctx(L);
	tau_extension_ui_request request;
	tau_extension_ui_response response;
	tau_error error;
	tau_status status;
	const char *key = luaL_checkstring(L, 1);
	const char **lines = NULL;
	size_t count = 0;
	size_t i;

	if (!lua_isnoneornil(L, 2)) {
		luaL_checktype(L, 2, LUA_TTABLE);
		count = lua_rawlen(L, 2);
		if (count != 0) {
			lines = (const char **)calloc(count, sizeof(*lines));
			if (lines == NULL) {
				return luaL_error(L, "out of memory reading ui.set_widget lines");
			}
		}
		for (i = 0; i < count; i++) {
			lua_rawgeti(L, 2, (lua_Integer)(i + 1));
			if (!lua_isstring(L, -1)) {
				free(lines);
				return luaL_error(L, "ui.set_widget lines must be strings");
			}
			lines[i] = lua_tostring(L, -1);
			lua_pop(L, 1);
		}
	}
	memset(&request, 0, sizeof(request));
	request.method = TAU_EXTENSION_UI_SET_WIDGET;
	request.key = key;
	request.lines = lines;
	request.line_count = count;
	request.above_editor = lua_toboolean(L, 3) != 0;
	memset(&response, 0, sizeof(response));
	status = lua_ui_send(ctx, &request, &response, &error);
	free(lines);
	if (status != TAU_STATUS_OK) {
		free(response.value);
		return lua_ui_fail(L, status, &error);
	}
	lua_pushboolean(L, 1);
	return 1;
}

static int lua_ui_set_title(lua_State *L) {
	tau_extension_context *ctx = lua_ui_ctx(L);
	tau_extension_ui_request request;
	tau_extension_ui_response response;
	tau_error error;
	tau_status status;
	const char *title = luaL_checkstring(L, 1);

	memset(&request, 0, sizeof(request));
	request.method = TAU_EXTENSION_UI_SET_TITLE;
	request.title = title;
	memset(&response, 0, sizeof(response));
	status = lua_ui_send(ctx, &request, &response, &error);
	free(response.value);
	if (status != TAU_STATUS_OK) {
		return lua_ui_fail(L, status, &error);
	}
	lua_pushboolean(L, 1);
	return 1;
}

static int lua_ui_set_editor_text(lua_State *L) {
	tau_extension_context *ctx = lua_ui_ctx(L);
	tau_extension_ui_request request;
	tau_extension_ui_response response;
	tau_error error;
	tau_status status;
	const char *text = luaL_checkstring(L, 1);

	memset(&request, 0, sizeof(request));
	request.method = TAU_EXTENSION_UI_SET_EDITOR_TEXT;
	request.text = text;
	memset(&response, 0, sizeof(response));
	status = lua_ui_send(ctx, &request, &response, &error);
	free(response.value);
	if (status != TAU_STATUS_OK) {
		return lua_ui_fail(L, status, &error);
	}
	lua_pushboolean(L, 1);
	return 1;
}

static void push_ui_table(lua_State *L, tau_extension_context *ctx) {
	lua_newtable(L);
	lua_pushboolean(L, tau_extension_context_has_ui(ctx));
	lua_setfield(L, -2, "available");
	lua_pushcfunction(L, lua_ui_select);
	lua_setfield(L, -2, "select");
	lua_pushcfunction(L, lua_ui_confirm);
	lua_setfield(L, -2, "confirm");
	lua_pushcfunction(L, lua_ui_input);
	lua_setfield(L, -2, "input");
	lua_pushcfunction(L, lua_ui_editor);
	lua_setfield(L, -2, "editor");
	lua_pushcfunction(L, lua_ui_notify);
	lua_setfield(L, -2, "notify");
	lua_pushcfunction(L, lua_ui_set_status);
	lua_setfield(L, -2, "set_status");
	lua_pushcfunction(L, lua_ui_set_widget);
	lua_setfield(L, -2, "set_widget");
	lua_pushcfunction(L, lua_ui_set_title);
	lua_setfield(L, -2, "set_title");
	lua_pushcfunction(L, lua_ui_set_editor_text);
	lua_setfield(L, -2, "set_editor_text");
}

typedef struct {
	int function_ref;
	tau_extension_context *ctx;
	const char *input;
	bool is_command;
} tau_lua_callback_call;

static int lua_invoke_callback(lua_State *L) {
	tau_lua_callback_call *call = (tau_lua_callback_call *)lua_touserdata(L, 1);

	if (call == NULL) {
		return luaL_error(L, "missing Lua callback context");
	}
	lua_rawgeti(L, LUA_REGISTRYINDEX, call->function_ref);
	lua_newtable(L);
	if (call->is_command) {
		lua_pushstring(L, call->input != NULL ? call->input : "");
		lua_setfield(L, -2, "arguments");
	} else {
		lua_pushstring(L, call->input != NULL ? call->input : "{}");
		lua_setfield(L, -2, "arguments_json");
	}
	lua_pushstring(L, tau_extension_context_cwd(call->ctx) != NULL
						  ? tau_extension_context_cwd(call->ctx)
						  : "");
	lua_setfield(L, -2, "cwd");
	lua_pushlightuserdata(L, call->ctx);
	lua_rawsetp(L, LUA_REGISTRYINDEX, &lua_ui_ctx_key);
	push_ui_table(L, call->ctx);
	lua_setfield(L, -2, "ui");
	lua_call(L, 1, 1);
	return 1;
}

static int lua_run_callback(tau_lua_extension *extension, tau_lua_callback_call *call) {
	lua_State *L;
	int rc;

	if (extension == NULL || extension->L == NULL || call == NULL) {
		return LUA_ERRRUN;
	}
	L = extension->L;
	lua_quota_begin(extension);
	extension->memory_enforced = false;
	if (!lua_checkstack(L, 4)) {
		extension->memory_limit_hit = true;
		extension->memory_enforced = true;
		lua_quota_end(extension);
		extension->memory_enforced = false;
		return LUA_ERRMEM;
	}
	lua_pushcfunction(L, lua_invoke_callback);
	lua_pushlightuserdata(L, call);
	extension->memory_enforced = true;
	rc = lua_pcall(L, 1, 1, 0);
	lua_quota_end(extension);
	extension->memory_enforced = false;
	lua_pushnil(L);
	lua_rawsetp(L, LUA_REGISTRYINDEX, &lua_ui_ctx_key);
	return rc;
}

static int lua_tool_execute(tau_extension_context *ctx, const char *arguments_json,
							tau_extension_result *result, void *userdata) {
	tau_lua_tool *tool = (tau_lua_tool *)userdata;
	tau_lua_extension *extension;
	lua_State *L;
	tau_lua_callback_call call;
	bool is_error = false;
	int rc;

	if (tool == NULL || tool->L == NULL || tool->extension == NULL || result == NULL) {
		return 1;
	}
	L = tool->L;
	extension = tool->extension;
	memset(&call, 0, sizeof(call));
	call.function_ref = tool->function_ref;
	call.ctx = ctx;
	call.input = arguments_json;
	call.is_command = false;
	rc = lua_run_callback(extension, &call);
	if (rc != LUA_OK || extension->instruction_limit_hit || extension->memory_limit_hit) {
		char quota[160];
		const char *detail = rc != LUA_OK && lua_gettop(L) > 0 ? lua_tostring(L, -1) : NULL;
		const char *message = "Lua tool failed";

		if (lua_quota_message(extension, quota, sizeof(quota))) {
			message = quota;
		} else if (detail != NULL) {
			message = detail;
		}
		(void)tau_extension_result_set_error(result, message, strlen(message));
		if (lua_gettop(L) > 0) {
			lua_pop(L, 1);
		}
		return 1;
	}
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		return 0;
	}
	if (lua_isstring(L, -1)) {
		size_t len = 0;
		const char *text = lua_tolstring(L, -1, &len);
		rc = (int)tau_extension_result_set_text(result, text, len);
		lua_pop(L, 1);
		return rc == 0 ? 0 : 1;
	}
	if (!lua_istable(L, -1)) {
		(void)tau_extension_result_set_error(result,
											 "Lua tool must return a string, table or nil",
											 strlen("Lua tool must return a string, table or nil"));
		lua_pop(L, 1);
		return 1;
	}

	lua_getfield(L, -1, "text");
	if (lua_isstring(L, -1)) {
		size_t len = 0;
		const char *text = lua_tolstring(L, -1, &len);
		if (tau_extension_result_set_text(result, text, len) != 0) {
			lua_pop(L, 2);
			return 1;
		}
	}
	lua_pop(L, 1);

	lua_getfield(L, -1, "error");
	if (lua_isstring(L, -1)) {
		size_t len = 0;
		const char *text = lua_tolstring(L, -1, &len);
		if (tau_extension_result_set_error(result, text, len) != 0) {
			lua_pop(L, 2);
			return 1;
		}
		is_error = true;
	}
	lua_pop(L, 1);

	lua_getfield(L, -1, "details_json");
	if (lua_isstring(L, -1)) {
		const char *json = lua_tostring(L, -1);
		if (tau_extension_result_set_details_json(result, json) != 0) {
			(void)tau_extension_result_set_error(result, "invalid details_json",
												 strlen("invalid details_json"));
			lua_pop(L, 2);
			return 1;
		}
	}
	lua_pop(L, 1);

	lua_getfield(L, -1, "terminate");
	if (lua_isboolean(L, -1)) {
		(void)tau_extension_result_set_terminate(result, lua_toboolean(L, -1) != 0);
	}
	lua_pop(L, 2);
	return is_error ? 1 : 0;
}

static int lua_command_execute(tau_extension_context *ctx, const char *args,
							   tau_extension_command_result *result, void *userdata) {
	tau_lua_command *command = (tau_lua_command *)userdata;
	tau_lua_extension *extension;
	lua_State *L;
	tau_lua_callback_call call;
	bool is_error = false;
	int rc;

	if (command == NULL || command->L == NULL || command->extension == NULL ||
		result == NULL) {
		return 1;
	}
	L = command->L;
	extension = command->extension;
	memset(&call, 0, sizeof(call));
	call.function_ref = command->function_ref;
	call.ctx = ctx;
	call.input = args;
	call.is_command = true;
	rc = lua_run_callback(extension, &call);
	if (rc != LUA_OK || extension->instruction_limit_hit || extension->memory_limit_hit) {
		char quota[160];
		const char *detail = rc != LUA_OK && lua_gettop(L) > 0 ? lua_tostring(L, -1) : NULL;
		const char *message = "Lua command failed";

		if (lua_quota_message(extension, quota, sizeof(quota))) {
			message = quota;
		} else if (detail != NULL) {
			message = detail;
		}
		(void)tau_extension_command_result_set_error(result, message, strlen(message));
		if (lua_gettop(L) > 0) {
			lua_pop(L, 1);
		}
		return 1;
	}
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		return 0;
	}
	if (lua_isstring(L, -1)) {
		size_t len = 0;
		const char *prompt = lua_tolstring(L, -1, &len);
		rc = (int)tau_extension_command_result_set_prompt(result, prompt, len);
		lua_pop(L, 1);
		return rc == 0 ? 0 : 1;
	}
	if (!lua_istable(L, -1)) {
		(void)tau_extension_command_result_set_error(
			result, "Lua command must return nil, a string or a table",
			strlen("Lua command must return nil, a string or a table"));
		lua_pop(L, 1);
		return 1;
	}

	lua_getfield(L, -1, "prompt");
	if (lua_isstring(L, -1)) {
		size_t len = 0;
		const char *prompt = lua_tolstring(L, -1, &len);
		if (tau_extension_command_result_set_prompt(result, prompt, len) != 0) {
			lua_pop(L, 2);
			return 1;
		}
	}
	lua_pop(L, 1);

	lua_getfield(L, -1, "error");
	if (lua_isstring(L, -1)) {
		size_t len = 0;
		const char *text = lua_tolstring(L, -1, &len);
		if (tau_extension_command_result_set_error(result, text, len) != 0) {
			lua_pop(L, 2);
			return 1;
		}
		is_error = true;
	}
	lua_pop(L, 1);

	lua_pop(L, 1);
	return is_error ? 1 : 0;
}

static int read_string_field(lua_State *L, int index, const char *name, const char **out,
							 tau_error *error, bool required) {
	lua_getfield(L, index, name);
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		if (required) {
			if (error != NULL) {
				error->code = TAU_STATUS_INVALID;
				(void)snprintf(error->message, sizeof(error->message),
							   "Lua extension value is missing '%s'", name);
			}
			return TAU_ERR_INVALID;
		}
		*out = NULL;
		return TAU_OK;
	}
	if (!lua_isstring(L, -1)) {
		lua_pop(L, 1);
		if (error != NULL) {
			error->code = TAU_STATUS_INVALID;
			(void)snprintf(error->message, sizeof(error->message),
						   "Lua extension field '%s' must be a string", name);
		}
		return TAU_ERR_INVALID;
	}
	*out = lua_tostring(L, -1);
	lua_pop(L, 1);
	return TAU_OK;
}

static void lua_extension_free(tau_lua_extension *extension) {
	size_t i;

	if (extension == NULL) {
		return;
	}
	if (extension->L != NULL) {
		for (i = 0; i < extension->tool_count; i++) {
			if (extension->tools[i].function_ref != LUA_NOREF) {
				luaL_unref(extension->L, LUA_REGISTRYINDEX,
						   extension->tools[i].function_ref);
			}
		}
		for (i = 0; i < extension->command_count; i++) {
			if (extension->commands[i].function_ref != LUA_NOREF) {
				luaL_unref(extension->L, LUA_REGISTRYINDEX,
						   extension->commands[i].function_ref);
			}
		}
		lua_close(extension->L);
	}
	free(extension->tools);
	free(extension->commands);
	free(extension);
}

void tau_extension__lua_free_all(tau_extension_host *host) {
	size_t i;

	if (host == NULL) {
		return;
	}
	for (i = 0; i < host->lua_count; i++) {
		lua_extension_free((tau_lua_extension *)host->lua_states[i]);
	}
	host->lua_count = 0;
}

tau_status tau_extension_host_load_lua(tau_extension_host *host, const char *path,
									   tau_error *error) {
	lua_State *L = NULL;
	tau_lua_extension *extension = NULL;
	size_t before_tools;
	size_t before_commands;
	size_t count;
	size_t i;
	tau_err track_err;
	tau_status status = TAU_STATUS_OK;

	if (host == NULL || path == NULL || path[0] == '\0') {
		if (error != NULL) {
			error->code = TAU_STATUS_INVALID;
			(void)snprintf(error->message, sizeof(error->message), "invalid Lua extension path");
		}
		return TAU_STATUS_INVALID;
	}
	before_tools = host->tool_count;
	before_commands = host->command_count;
	extension = (tau_lua_extension *)calloc(1, sizeof(*extension));
	if (extension == NULL) {
		if (error != NULL) {
			error->code = TAU_STATUS_NOMEM;
			(void)snprintf(error->message, sizeof(error->message),
						   "out of memory creating Lua extension");
		}
		return TAU_STATUS_NOMEM;
	}
	extension->memory_limit = host->lua_memory_limit;
	extension->instruction_limit = host->lua_instruction_limit;
	L = lua_newstate(lua_allocator, extension);
	if (L == NULL) {
		if (error != NULL) {
			error->code = TAU_STATUS_NOMEM;
			(void)snprintf(error->message, sizeof(error->message),
						   "out of memory creating Lua state");
		}
		lua_extension_free(extension);
		return TAU_STATUS_NOMEM;
	}
	extension->L = L;
	lua_pushcfunction(L, lua_open_sandbox);
	if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
		lua_error_message(error, L, "Lua extension sandbox failed");
		status = TAU_STATUS_STATE;
		goto fail;
	}
	if (extension->memory_used > extension->memory_limit) {
		if (error != NULL) {
			error->code = TAU_STATUS_STATE;
			(void)snprintf(error->message, sizeof(error->message),
						   "Lua memory quota exceeded during sandbox setup (%zu bytes)",
						   extension->memory_limit);
		}
		status = TAU_STATUS_STATE;
		goto fail;
	}
	extension->memory_enforced = true;
	lua_quota_begin(extension);
	extension->memory_enforced = false;
	if (!lua_checkstack(L, 4)) {
		extension->memory_limit_hit = true;
		extension->memory_enforced = true;
		lua_quota_end(extension);
		lua_execution_error(error, extension, L, "Lua extension load failed");
		status = TAU_STATUS_STATE;
		goto fail;
	}
	lua_pushcfunction(L, lua_load_extension_file);
	(void)lua_pushstring(L, path);
	extension->memory_enforced = true;
	if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
		lua_quota_end(extension);
		lua_execution_error(error, extension, L, "Lua extension load failed");
		status = TAU_STATUS_STATE;
		goto fail;
	}
	if (lua_pcall(L, 0, 1, 0) != LUA_OK) {
		lua_quota_end(extension);
		lua_execution_error(error, extension, L, "Lua extension load failed");
		status = TAU_STATUS_STATE;
		goto fail;
	}
	lua_quota_end(extension);
	extension->memory_enforced = false;
	if (extension->instruction_limit_hit || extension->memory_limit_hit) {
		lua_execution_error(error, extension, L, "Lua extension load failed");
		status = TAU_STATUS_STATE;
		goto fail;
	}
	if (!lua_istable(L, -1)) {
		if (error != NULL) {
			error->code = TAU_STATUS_INVALID;
			(void)snprintf(error->message, sizeof(error->message),
						   "Lua extension must return a table");
		}
		status = TAU_STATUS_INVALID;
		goto fail;
	}

	lua_getfield(L, -1, "tools");
	if (!lua_isnil(L, -1) && !lua_istable(L, -1)) {
		if (error != NULL) {
			error->code = TAU_STATUS_INVALID;
			(void)snprintf(error->message, sizeof(error->message),
						   "Lua extension 'tools' must be a table");
		}
		status = TAU_STATUS_INVALID;
		goto fail;
	}
	count = lua_istable(L, -1) ? lua_rawlen(L, -1) : 0;
	if (count != 0) {
		extension->tools =
			(tau_lua_tool *)calloc(count, sizeof(*extension->tools));
		if (extension->tools == NULL) {
			if (error != NULL) {
				error->code = TAU_STATUS_NOMEM;
				(void)snprintf(error->message, sizeof(error->message),
							   "out of memory creating Lua tools");
			}
			status = TAU_STATUS_NOMEM;
			goto fail;
		}
	}
	for (i = 0; i < count; i++) {
		extension->tools[i].function_ref = LUA_NOREF;
	}
	for (i = 0; i < count; i++) {
		tau_lua_tool *slot = &extension->tools[i];
		tau_extension_tool tool;
		const char *name = NULL;
		const char *description = NULL;
		const char *parameters = NULL;

		lua_rawgeti(L, -1, (lua_Integer)(i + 1));
		if (!lua_istable(L, -1)) {
			if (error != NULL) {
				error->code = TAU_STATUS_INVALID;
				(void)snprintf(error->message, sizeof(error->message),
							   "Lua tools[%zu] must be a table", i + 1);
			}
			status = TAU_STATUS_INVALID;
			goto fail;
		}
		if (read_string_field(L, -1, "name", &name, error, true) != TAU_OK ||
			read_string_field(L, -1, "description", &description, error, false) != TAU_OK ||
			read_string_field(L, -1, "parameters", &parameters, error, true) != TAU_OK) {
			status = TAU_STATUS_INVALID;
			goto fail;
		}
		lua_getfield(L, -1, "execute");
		if (!lua_isfunction(L, -1)) {
			lua_pop(L, 1);
			if (error != NULL) {
				error->code = TAU_STATUS_INVALID;
				(void)snprintf(error->message, sizeof(error->message),
							   "Lua tool '%s' is missing execute", name != NULL ? name : "");
			}
			status = TAU_STATUS_INVALID;
			goto fail;
		}
		slot->L = L;
		slot->host = host;
		slot->extension = extension;
		slot->function_ref = luaL_ref(L, LUA_REGISTRYINDEX);
		extension->tool_count = i + 1;

		memset(&tool, 0, sizeof(tool));
		tool.abi_version = TAU_EXTENSION_ABI_VERSION;
		tool.name = name;
		tool.description = description != NULL ? description : "";
		tool.parameters_json = parameters;
		tool.execute = lua_tool_execute;
		tool.userdata = slot;
		status = tau_extension_host_register_tool(host, &tool, error);
		if (status != TAU_STATUS_OK) {
			goto fail;
		}
		lua_pop(L, 1);
	}
	lua_pop(L, 1);

	lua_getfield(L, -1, "commands");
	if (!lua_isnil(L, -1) && !lua_istable(L, -1)) {
		if (error != NULL) {
			error->code = TAU_STATUS_INVALID;
			(void)snprintf(error->message, sizeof(error->message),
						   "Lua extension 'commands' must be a table");
		}
		status = TAU_STATUS_INVALID;
		goto fail;
	}
	count = lua_istable(L, -1) ? lua_rawlen(L, -1) : 0;
	if (count != 0) {
		extension->commands =
			(tau_lua_command *)calloc(count, sizeof(*extension->commands));
		if (extension->commands == NULL) {
			if (error != NULL) {
				error->code = TAU_STATUS_NOMEM;
				(void)snprintf(error->message, sizeof(error->message),
							   "out of memory creating Lua commands");
			}
			status = TAU_STATUS_NOMEM;
			goto fail;
		}
	}
	for (i = 0; i < count; i++) {
		extension->commands[i].function_ref = LUA_NOREF;
	}
	for (i = 0; i < count; i++) {
		tau_lua_command *slot = &extension->commands[i];
		tau_extension_command command;
		const char *name = NULL;
		const char *description = NULL;

		lua_rawgeti(L, -1, (lua_Integer)(i + 1));
		if (!lua_istable(L, -1)) {
			if (error != NULL) {
				error->code = TAU_STATUS_INVALID;
				(void)snprintf(error->message, sizeof(error->message),
							   "Lua commands[%zu] must be a table", i + 1);
			}
			status = TAU_STATUS_INVALID;
			goto fail;
		}
		if (read_string_field(L, -1, "name", &name, error, true) != TAU_OK ||
			read_string_field(L, -1, "description", &description, error, false) !=
				TAU_OK) {
			status = TAU_STATUS_INVALID;
			goto fail;
		}
		lua_getfield(L, -1, "execute");
		if (!lua_isfunction(L, -1)) {
			lua_pop(L, 1);
			if (error != NULL) {
				error->code = TAU_STATUS_INVALID;
				(void)snprintf(error->message, sizeof(error->message),
							   "Lua command '%s' is missing execute",
							   name != NULL ? name : "");
			}
			status = TAU_STATUS_INVALID;
			goto fail;
		}
		slot->L = L;
		slot->host = host;
		slot->extension = extension;
		slot->function_ref = luaL_ref(L, LUA_REGISTRYINDEX);
		extension->command_count = i + 1;

		memset(&command, 0, sizeof(command));
		command.abi_version = TAU_EXTENSION_ABI_VERSION;
		command.name = name;
		command.description = description != NULL ? description : "";
		command.execute = lua_command_execute;
		command.userdata = slot;
		status = tau_extension_host_register_command(host, &command, error);
		if (status != TAU_STATUS_OK) {
			goto fail;
		}
		lua_pop(L, 1);
	}
	lua_pop(L, 1);

	if (extension->tool_count == 0 && extension->command_count == 0) {
		if (error != NULL) {
			error->code = TAU_STATUS_INVALID;
			(void)snprintf(error->message, sizeof(error->message),
						   "Lua extension must define at least one tool or command");
		}
		status = TAU_STATUS_INVALID;
		goto fail;
	}
	lua_pop(L, 1);
	tau_err_clear(&track_err);
	if (tau_extension_host__track_lua(host, extension, &track_err) != TAU_OK) {
		tau_extension__set_public_error(error, &track_err);
		status = TAU_STATUS_NOMEM;
		goto fail;
	}
	return TAU_STATUS_OK;

fail:
	if (extension != NULL) {
		extension->memory_enforced = false;
	}
	tau_extension_host__truncate_tools(host, before_tools);
	tau_extension_host__truncate_commands(host, before_commands);
	if (L != NULL) {
		lua_settop(L, 0);
	}
	lua_extension_free(extension);
	return status;
}

#else

void tau_extension__lua_free_all(tau_extension_host *host) {
	(void)host;
}

tau_status tau_extension_host_load_lua(tau_extension_host *host, const char *path,
									   tau_error *error) {
	tau_err err;

	(void)host;
	(void)path;
	tau_err_clear(&err);
	tau_err_set(&err, TAU_ERR_UNSUPPORTED, "extension",
				"tau was built without Lua 5.4 support");
	tau_extension__set_public_error(error, &err);
	return TAU_STATUS_UNSUPPORTED;
}

#endif
