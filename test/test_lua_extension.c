#include "agent/types.h"
#include "ext/extension.h"
#include "tau/extension.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static int ui_notify_calls;
static int ui_set_status_calls;
static int ui_set_widget_calls;
static int ui_set_title_calls;
static int ui_set_editor_text_calls;

static char *ui_dup(const char *text) {
	size_t len = strlen(text);
	char *copy = (char *)malloc(len + 1);

	if (copy != NULL) {
		memcpy(copy, text, len + 1);
	}
	return copy;
}

static tau_status fake_ui_request(void *ctx, const tau_extension_ui_request *request,
								  tau_extension_ui_response *response, tau_error *error) {
	(void)ctx;
	(void)error;
	if (request == NULL || response == NULL) {
		return TAU_STATUS_INVALID;
	}
	switch (request->method) {
	case TAU_EXTENSION_UI_SELECT:
		response->value = ui_dup(request->option_count > 1 ? request->options[1] : "");
		return response->value != NULL ? TAU_STATUS_OK : TAU_STATUS_NOMEM;
	case TAU_EXTENSION_UI_CONFIRM:
		response->confirmed = true;
		return TAU_STATUS_OK;
	case TAU_EXTENSION_UI_INPUT:
	case TAU_EXTENSION_UI_EDITOR:
		response->value = ui_dup("typed");
		return response->value != NULL ? TAU_STATUS_OK : TAU_STATUS_NOMEM;
	case TAU_EXTENSION_UI_NOTIFY:
		ui_notify_calls++;
		return TAU_STATUS_OK;
	case TAU_EXTENSION_UI_SET_STATUS:
		ui_set_status_calls++;
		return TAU_STATUS_OK;
	case TAU_EXTENSION_UI_SET_WIDGET:
		ui_set_widget_calls++;
		return TAU_STATUS_OK;
	case TAU_EXTENSION_UI_SET_TITLE:
		ui_set_title_calls++;
		return TAU_STATUS_OK;
	case TAU_EXTENSION_UI_SET_EDITOR_TEXT:
		ui_set_editor_text_calls++;
		return TAU_STATUS_OK;
	default:
		return TAU_STATUS_OK;
	}
}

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
	tau_agent_tool tools[5];
	size_t count = 0;
	tau_agent_tool_result result;
	tau_extension_command_result *command_result;
	tau_error command_error;
	tau_status status;

	memset(&error, 0, sizeof(error));
	host = tau_extension_host_new("/tmp/tau-lua-test", &error);
	TAU_CHECK(host != NULL);
	status = tau_extension_host_load_lua(host, TAU_TEST_FIXTURE_DIR "/extensions/sample.lua",
										 &error);
	TAU_CHECK_INT_EQ(status, TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(tau_extension_host_tool_count(host), 4);
	TAU_CHECK_STR_EQ(tau_extension_host_tool_at(host, 0)->name, "lua_echo");
	TAU_CHECK_INT_EQ(tau_extension_host_command_count(host), 5);
	TAU_CHECK_STR_EQ(tau_extension_host_command_at(host, 0)->name, "lua_cmd");
	TAU_CHECK_STR_EQ(tau_extension_host_command_at(host, 1)->name, "lua_cmd_string");
	TAU_CHECK_STR_EQ(tau_extension_host_command_at(host, 2)->name, "lua_cmd_error");
	TAU_CHECK_STR_EQ(tau_extension_host_command_at(host, 3)->name, "lua_cmd_note");
	TAU_CHECK_STR_EQ(tau_extension_host_command_at(host, 4)->name, "lua_cmd_ui");
	TAU_CHECK_INT_EQ(tau_extension_host_append_agent_tools(host, tools, 5, &count, NULL), TAU_OK);
	TAU_CHECK_INT_EQ(count, 4);

	memset(&command_error, 0, sizeof(command_error));
	command_result = tau_extension_host_execute_command(host, "lua_cmd", "hi", &command_error);
	TAU_CHECK(command_result != NULL);
	TAU_CHECK_STR_EQ(tau_extension_command_result_prompt(command_result),
					 "lua-cmd:hi:/tmp/tau-lua-test");
	TAU_CHECK(tau_extension_command_result_error(command_result) == NULL);
	tau_extension_command_result_free(command_result);

	command_result = tau_extension_host_execute_command(host, "lua_cmd_string", "str",
														&command_error);
	TAU_CHECK(command_result != NULL);
	TAU_CHECK_STR_EQ(tau_extension_command_result_prompt(command_result), "lua-string:str");
	tau_extension_command_result_free(command_result);

	command_result = tau_extension_host_execute_command(host, "lua_cmd_error", "", &command_error);
	TAU_CHECK(command_result != NULL);
	TAU_CHECK_STR_EQ(tau_extension_command_result_error(command_result), "lua command boom");
	TAU_CHECK(tau_extension_command_result_prompt(command_result) == NULL);
	tau_extension_command_result_free(command_result);

	command_result = tau_extension_host_execute_command(host, "lua_cmd_note", "note",
														&command_error);
	TAU_CHECK(command_result != NULL);
	TAU_CHECK(tau_extension_command_result_prompt(command_result) == NULL);
	TAU_CHECK(tau_extension_command_result_error(command_result) == NULL);
	tau_extension_command_result_free(command_result);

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

	/* Without a backend, Lua dialogs return nil/false and setters are no-ops. */
	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&tools[3], "{}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "false:nil:false:nil:nil:nil");
	tau_agent_tool_result_free(&result);

	{
		tau_extension_ui ui;

		memset(&ui, 0, sizeof(ui));
		ui.abi_version = TAU_EXTENSION_UI_ABI_VERSION;
		ui.request = fake_ui_request;
		TAU_CHECK_INT_EQ(tau_extension_host_set_ui(host, &ui, &error), TAU_STATUS_OK);
	}
	ui_notify_calls = 0;
	ui_set_status_calls = 0;
	ui_set_widget_calls = 0;
	ui_set_title_calls = 0;
	ui_set_editor_text_calls = 0;
	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&tools[3], "{}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "true:two:true:typed:typed:two");
	TAU_CHECK_INT_EQ(ui_notify_calls, 1);
	TAU_CHECK_INT_EQ(ui_set_status_calls, 1);
	TAU_CHECK_INT_EQ(ui_set_widget_calls, 1);
	TAU_CHECK_INT_EQ(ui_set_title_calls, 1);
	TAU_CHECK_INT_EQ(ui_set_editor_text_calls, 1);
	tau_agent_tool_result_free(&result);

	ui_notify_calls = 0;
	command_result = tau_extension_host_execute_command(host, "lua_cmd_note", "with-ui",
														&command_error);
	TAU_CHECK(command_result != NULL);
	TAU_CHECK(tau_extension_command_result_prompt(command_result) == NULL);
	TAU_CHECK_INT_EQ(ui_notify_calls, 1);
	tau_extension_command_result_free(command_result);

	tau_extension_host_free(host);

	memset(&error, 0, sizeof(error));
	host = tau_extension_host_new("/tmp", &error);
	TAU_CHECK(host != NULL);
	status = tau_extension_host_load_lua(
		host, TAU_TEST_FIXTURE_DIR "/extensions/commands_only.lua", &error);
	TAU_CHECK_INT_EQ(status, TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(tau_extension_host_tool_count(host), 0);
	TAU_CHECK_INT_EQ(tau_extension_host_command_count(host), 1);
	command_result = tau_extension_host_execute_command(host, "only_cmd", "hello",
														&command_error);
	TAU_CHECK(command_result != NULL);
	TAU_CHECK_STR_EQ(tau_extension_command_result_prompt(command_result), "only:hello");
	tau_extension_command_result_free(command_result);
	tau_extension_host_free(host);

	memset(&error, 0, sizeof(error));
	host = tau_extension_host_new("/tmp", &error);
	TAU_CHECK(host != NULL);
	status = tau_extension_host_load_lua(host, TAU_TEST_FIXTURE_DIR "/extensions/empty.lua",
										 &error);
	TAU_CHECK_INT_EQ(status, TAU_STATUS_INVALID);
	TAU_CHECK(error.message[0] != '\0');
	TAU_CHECK_INT_EQ(tau_extension_host_tool_count(host), 0);
	TAU_CHECK_INT_EQ(tau_extension_host_command_count(host), 0);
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
