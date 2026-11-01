#include "agent/types.h"
#include "ext/extension.h"
#include "tau/extension.h"
#include "test.h"

#include <string.h>

static int shutdown_calls;

static int c_echo(tau_extension_context *ctx, const char *arguments_json,
				  tau_extension_result *result, void *userdata) {
	(void)ctx;
	(void)userdata;
	return (int)tau_extension_result_set_text(result, arguments_json, strlen(arguments_json));
}

static int c_error(tau_extension_context *ctx, const char *arguments_json,
				   tau_extension_result *result, void *userdata) {
	(void)ctx;
	(void)arguments_json;
	(void)userdata;
	(void)tau_extension_result_set_error(result, "extension error", strlen("extension error"));
	return 1;
}

static int c_meta(tau_extension_context *ctx, const char *arguments_json,
				  tau_extension_result *result, void *userdata) {
	(void)arguments_json;
	(void)userdata;
	(void)tau_extension_result_set_text(result, "meta", strlen("meta"));
	(void)tau_extension_result_set_details_json(result, "{\"ok\":true}");
	(void)tau_extension_result_set_terminate(result, true);
	return tau_extension_context_cwd(ctx) != NULL ? 0 : 1;
}

static int c_cwd(tau_extension_context *ctx, const char *arguments_json,
				 tau_extension_result *result, void *userdata) {
	const char *cwd = tau_extension_context_cwd(ctx);
	(void)arguments_json;
	(void)userdata;
	return (int)tau_extension_result_set_text(result, cwd, strlen(cwd));
}

static int test_init(tau_extension_host *host, tau_error *error) {
	tau_extension_tool tools[] = {
		{TAU_EXTENSION_ABI_VERSION, "c_echo", "echo", "{\"type\":\"object\"}", c_echo, NULL},
		{TAU_EXTENSION_ABI_VERSION, "c_error", "error", "{\"type\":\"object\"}", c_error, NULL},
		{TAU_EXTENSION_ABI_VERSION, "c_meta", "meta", "{\"type\":\"object\"}", c_meta, NULL},
		{TAU_EXTENSION_ABI_VERSION, "c_cwd", "cwd", "{\"type\":\"object\"}", c_cwd, NULL},
	};
	size_t i;

	for (i = 0; i < sizeof(tools) / sizeof(tools[0]); i++) {
		if (tau_extension_host_register_tool(host, &tools[i], error) != TAU_STATUS_OK) {
			return 1;
		}
	}
	return 0;
}

static void test_shutdown(void) {
	shutdown_calls++;
}

static int rollback_init(tau_extension_host *host, tau_error *error) {
	tau_extension_tool tool = {
		TAU_EXTENSION_ABI_VERSION, "rollback", "rollback", "{\"type\":\"object\"}", c_echo, NULL,
	};

	if (tau_extension_host_register_tool(host, &tool, error) != TAU_STATUS_OK) {
		return 1;
	}
	if (error != NULL) {
		error->code = TAU_STATUS_STATE;
		(void)snprintf(error->message, sizeof(error->message), "intentional init failure");
	}
	return 1;
}

static int duplicate_init(tau_extension_host *host, tau_error *error) {
	tau_extension_tool tool = {
		TAU_EXTENSION_ABI_VERSION, "duplicate", "duplicate", "{\"type\":\"object\"}", c_echo, NULL,
	};

	if (tau_extension_host_register_tool(host, &tool, error) != TAU_STATUS_OK) {
		return 1;
	}
	return tau_extension_host_register_tool(host, &tool, error) == TAU_STATUS_OK ? 0 : 1;
}

static int call_tool(const tau_agent_tool *tool, const char *arguments_json,
					 tau_agent_tool_result *result) {
	tau_agent_tool_call call;
	tau_err err;
	int rc;

	memset(&call, 0, sizeof(call));
	call.name = tool->name;
	call.arguments_json = arguments_json;
	tau_err_clear(&err);
	rc = tool->execute(NULL, &call, result, tool->userdata, &err);
	return rc;
}

int main(void) {
	tau_extension_host *host;
	tau_extension_host *loaded;
	tau_error error;
	tau_agent_tool agent_tools[4];
	size_t count = 0;
	tau_agent_tool_result result;
	tau_extension_tool invalid;
	tau_status status;

	memset(&error, 0, sizeof(error));
	host = tau_extension_host_new("/tmp/tau-ext-test", &error);
	TAU_CHECK(host != NULL);
	TAU_CHECK_STR_EQ(tau_extension_host_cwd(host), "/tmp/tau-ext-test");
	TAU_CHECK_INT_EQ(tau_extension_host_tool_count(host), 0);
	TAU_CHECK(tau_extension_host_tool_at(host, 0) == NULL);
	TAU_CHECK_INT_EQ(tau_extension_host_append_agent_tools(host, agent_tools, 0, &count, NULL),
					 TAU_OK);

	shutdown_calls = 0;
	status = tau_extension_host_load(host, test_init, test_shutdown, &error);
	TAU_CHECK_INT_EQ(status, TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(tau_extension_host_tool_count(host), 4);
	TAU_CHECK_STR_EQ(tau_extension_host_tool_at(host, 0)->name, "c_echo");
	TAU_CHECK_STR_EQ(tau_extension_host_tool_at(host, 0)->description, "echo");

	TAU_CHECK_INT_EQ(tau_extension_host_append_agent_tools(host, agent_tools, 4, &count, NULL),
					 TAU_OK);
	TAU_CHECK_INT_EQ(count, 4);
	TAU_CHECK_STR_EQ(agent_tools[0].name, "c_echo");
	TAU_CHECK(agent_tools[0].execute != NULL);
	TAU_CHECK(agent_tools[0].start == NULL);
	TAU_CHECK(agent_tools[0].cancel == NULL);

	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&agent_tools[0], "{\"text\":\"hi\"}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "{\"text\":\"hi\"}");
	TAU_CHECK(!result.is_error);
	tau_agent_tool_result_free(&result);

	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&agent_tools[1], "{}", &result), TAU_ERR_STATE);
	TAU_CHECK(result.is_error);
	TAU_CHECK_STR_EQ(result.text, "extension error");
	tau_agent_tool_result_free(&result);

	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&agent_tools[2], "{}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "meta");
	TAU_CHECK_STR_EQ(result.details_json, "{\"ok\":true}");
	TAU_CHECK(result.terminate);
	tau_agent_tool_result_free(&result);

	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&agent_tools[3], "{}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "/tmp/tau-ext-test");
	tau_agent_tool_result_free(&result);

	{
		tau_agent_tool conflict[5];
		size_t conflict_count = 1;

		memset(conflict, 0, sizeof(conflict));
		conflict[0].name = "c_echo";
		TAU_CHECK_INT_EQ(tau_extension_host_append_agent_tools(host, conflict, 5,
															 &conflict_count, NULL),
						 TAU_ERR_INVALID);
		TAU_CHECK_INT_EQ(conflict_count, 1);
	}

	TAU_CHECK_INT_EQ(tau_extension_host_append_agent_tools(host, agent_tools, 3, &count, NULL),
					 TAU_ERR_INVALID);

	memset(&invalid, 0, sizeof(invalid));
	invalid.abi_version = TAU_EXTENSION_ABI_VERSION + 1;
	invalid.name = "bad";
	invalid.parameters_json = "{}";
	invalid.execute = c_echo;
	TAU_CHECK_INT_EQ(tau_extension_host_register_tool(host, &invalid, &error),
					 TAU_STATUS_INVALID);

	tau_extension_host_free(host);
	TAU_CHECK_INT_EQ(shutdown_calls, 1);

	/* A failed init rolls back tools registered during the callback. */
	memset(&error, 0, sizeof(error));
	loaded = tau_extension_host_new("/tmp", &error);
	TAU_CHECK(loaded != NULL);
	TAU_CHECK_INT_EQ(tau_extension_host_load(loaded, rollback_init, NULL, &error),
					 TAU_STATUS_STATE);
	TAU_CHECK_INT_EQ(tau_extension_host_tool_count(loaded), 0);
	TAU_CHECK_INT_EQ(tau_extension_host_load(loaded, duplicate_init, NULL, &error),
					 TAU_STATUS_INVALID);
	TAU_CHECK_INT_EQ(tau_extension_host_tool_count(loaded), 0);
	tau_extension_host_free(loaded);

#ifdef TAU_TEST_EXTENSION_MODULE
	/* Load a real shared object exporting tau_extension_init(). */
	memset(&error, 0, sizeof(error));
	loaded = tau_extension_host_new("/tmp", &error);
	TAU_CHECK(loaded != NULL);
	status = tau_extension_host_load_c(loaded, TAU_TEST_EXTENSION_MODULE, &error);
	TAU_CHECK_INT_EQ(status, TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(tau_extension_host_tool_count(loaded), 1);
	count = 0;
	TAU_CHECK_INT_EQ(tau_extension_host_append_agent_tools(loaded, agent_tools, 1, &count, NULL),
					 TAU_OK);
	TAU_CHECK_INT_EQ(count, 1);
	TAU_CHECK_STR_EQ(agent_tools[0].name, "c_shared_echo");
	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&agent_tools[0], "shared", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "shared");
	tau_agent_tool_result_free(&result);
	tau_extension_host_free(loaded);
#endif

	/* Loading an absent shared object reports an error instead of crashing. */
	memset(&error, 0, sizeof(error));
	loaded = tau_extension_host_new("/tmp", &error);
	TAU_CHECK(loaded != NULL);
	status = tau_extension_host_load_c(loaded, "/tmp/tau-no-such-extension.so", &error);
	TAU_CHECK(status != TAU_STATUS_OK);
	TAU_CHECK(error.message[0] != '\0');
	tau_extension_host_free(loaded);

	TAU_TEST_REPORT("test_extension");
}
