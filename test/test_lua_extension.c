#include "agent/types.h"
#include "ext/extension.h"
#include "tau/extension.h"
#include "test.h"

#include <string.h>

static int call_tool(const tau_agent_tool *tool, const char *arguments_json,
					 tau_agent_tool_result *result) {
	tau_agent_tool_call call;
	tau_err err;

	memset(&call, 0, sizeof(call));
	call.name = tool->name;
	call.arguments_json = arguments_json;
	tau_err_clear(&err);
	return tool->execute(NULL, &call, result, tool->userdata, &err);
}

int main(void) {
	tau_extension_host *host;
	tau_error error;
	tau_agent_tool tools[4];
	size_t count = 0;
	tau_agent_tool_result result;
	tau_status status;

	memset(&error, 0, sizeof(error));
	host = tau_extension_host_new("/tmp/tau-lua-test", &error);
	TAU_CHECK(host != NULL);
	status = tau_extension_host_load_lua(host, TAU_TEST_FIXTURE_DIR "/extensions/sample.lua",
										 &error);
	TAU_CHECK_INT_EQ(status, TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(tau_extension_host_tool_count(host), 3);
	TAU_CHECK_STR_EQ(tau_extension_host_tool_at(host, 0)->name, "lua_echo");
	TAU_CHECK_INT_EQ(tau_extension_host_append_agent_tools(host, tools, 4, &count, NULL), TAU_OK);
	TAU_CHECK_INT_EQ(count, 3);

	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&tools[0], "{\"text\":\"hi\"}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "lua:{\"text\":\"hi\"}");
	TAU_CHECK_STR_EQ(result.details_json, "{\"lua\":true}");
	TAU_CHECK(!result.is_error);
	tau_agent_tool_result_free(&result);

	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&tools[1], "{}", &result), TAU_ERR_STATE);
	TAU_CHECK(result.is_error);
	TAU_CHECK_STR_EQ(result.text, "lua boom");
	tau_agent_tool_result_free(&result);

	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&tools[2], "{}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "nil:nil:nil");
	tau_agent_tool_result_free(&result);

	tau_extension_host_free(host);

	memset(&error, 0, sizeof(error));
	host = tau_extension_host_new("/tmp", &error);
	TAU_CHECK(host != NULL);
	status = tau_extension_host_load_lua(host, "/tmp/tau-no-such-extension.lua", &error);
	TAU_CHECK(status != TAU_STATUS_OK);
	TAU_CHECK(error.message[0] != '\0');
	TAU_CHECK_INT_EQ(tau_extension_host_tool_count(host), 0);
	tau_extension_host_free(host);

	TAU_TEST_REPORT("test_lua_extension");
}
