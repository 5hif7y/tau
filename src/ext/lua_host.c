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

typedef struct {
	lua_State *L;
	int function_ref;
	tau_extension_host *host;
} tau_lua_tool;

typedef struct {
	lua_State *L;
	tau_lua_tool *tools;
	size_t tool_count;
} tau_lua_extension;

static void lua_error_message(tau_error *error, lua_State *L, const char *prefix) {
	const char *detail = lua_tostring(L, -1);

	if (error != NULL) {
		error->code = TAU_STATUS_STATE;
		(void)snprintf(error->message, sizeof(error->message), "%s: %s", prefix,
					   detail != NULL ? detail : "unknown Lua error");
	}
}

static void sandbox_globals(lua_State *L) {
	static const char *const removed[] = {
		"io", "os", "package", "debug", "dofile", "loadfile", "require",
	};

	for (size_t i = 0; i < sizeof(removed) / sizeof(removed[0]); i++) {
		lua_pushnil(L);
		lua_setglobal(L, removed[i]);
	}
}

static int lua_tool_execute(tau_extension_context *ctx, const char *arguments_json,
							tau_extension_result *result, void *userdata) {
	tau_lua_tool *tool = (tau_lua_tool *)userdata;
	lua_State *L;
	bool is_error = false;
	int rc;

	if (tool == NULL || tool->L == NULL || result == NULL) {
		return 1;
	}
	L = tool->L;
	lua_rawgeti(L, LUA_REGISTRYINDEX, tool->function_ref);
	lua_newtable(L);
	lua_pushstring(L, arguments_json != NULL ? arguments_json : "{}");
	lua_setfield(L, -2, "arguments_json");
	lua_pushstring(L, tau_extension_context_cwd(ctx) != NULL ? tau_extension_context_cwd(ctx)
															  : "");
	lua_setfield(L, -2, "cwd");
	rc = lua_pcall(L, 1, 1, 0);
	if (rc != LUA_OK) {
		const char *detail = lua_tostring(L, -1);
		(void)tau_extension_result_set_error(result, detail != NULL ? detail : "Lua tool failed",
											 detail != NULL ? strlen(detail)
															: strlen("Lua tool failed"));
		lua_pop(L, 1);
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

static int read_tool_field(lua_State *L, int index, const char *name, const char **out,
						   tau_error *error, bool required) {
	lua_getfield(L, index, name);
	if (lua_isnil(L, -1)) {
		lua_pop(L, 1);
		if (required) {
			if (error != NULL) {
				error->code = TAU_STATUS_INVALID;
				(void)snprintf(error->message, sizeof(error->message),
							   "Lua tool is missing '%s'", name);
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
						   "Lua tool field '%s' must be a string", name);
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
		lua_close(extension->L);
	}
	free(extension->tools);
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
	size_t before;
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
	before = host->tool_count;
	L = luaL_newstate();
	if (L == NULL) {
		if (error != NULL) {
			error->code = TAU_STATUS_NOMEM;
			(void)snprintf(error->message, sizeof(error->message),
						   "out of memory creating Lua state");
		}
		return TAU_STATUS_NOMEM;
	}
	luaL_openlibs(L);
	sandbox_globals(L);
	if (luaL_loadfile(L, path) != LUA_OK || lua_pcall(L, 0, 1, 0) != LUA_OK) {
		lua_error_message(error, L, "Lua extension load failed");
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
	if (!lua_istable(L, -1)) {
		if (error != NULL) {
			error->code = TAU_STATUS_INVALID;
			(void)snprintf(error->message, sizeof(error->message),
						   "Lua extension 'tools' must be a table");
		}
		status = TAU_STATUS_INVALID;
		goto fail;
	}
	count = lua_rawlen(L, -1);
	extension = (tau_lua_extension *)calloc(1, sizeof(*extension));
	if (extension == NULL) {
		if (error != NULL) {
			error->code = TAU_STATUS_NOMEM;
			(void)snprintf(error->message, sizeof(error->message),
						   "out of memory creating Lua extension");
		}
		status = TAU_STATUS_NOMEM;
		goto fail;
	}
	extension->L = L;
	extension->tools = (tau_lua_tool *)calloc(count != 0 ? count : 1, sizeof(*extension->tools));
	if (extension->tools == NULL) {
		if (error != NULL) {
			error->code = TAU_STATUS_NOMEM;
			(void)snprintf(error->message, sizeof(error->message),
						   "out of memory creating Lua tools");
		}
		status = TAU_STATUS_NOMEM;
		goto fail;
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
		if (read_tool_field(L, -1, "name", &name, error, true) != TAU_OK ||
			read_tool_field(L, -1, "description", &description, error, false) != TAU_OK ||
			read_tool_field(L, -1, "parameters", &parameters, error, true) != TAU_OK) {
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
	lua_pop(L, 2);
	tau_err_clear(&track_err);
	if (tau_extension_host__track_lua(host, extension, &track_err) != TAU_OK) {
		tau_extension__set_public_error(error, &track_err);
		status = TAU_STATUS_NOMEM;
		goto fail;
	}
	return TAU_STATUS_OK;

fail:
	tau_extension_host__truncate_tools(host, before);
	if (L != NULL) {
		lua_settop(L, 0);
	}
	lua_extension_free(extension);
	if (L != NULL && extension == NULL) {
		lua_close(L);
	}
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
