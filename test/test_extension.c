#include "agent/types.h"
#include "ext/extension.h"
#include "tau/extension.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static int shutdown_calls;
static int ui_notify_calls;
static tau_extension_ui_method ui_last_method;
static char command_label_one[] = "cmd";
static char command_label_two[] = "cmd2";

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
	ui_last_method = request->method;
	switch (request->method) {
	case TAU_EXTENSION_UI_SELECT:
		if (request->option_count < 2) {
			return TAU_STATUS_STATE;
		}
		response->value = ui_dup(request->options[1]);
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
	default:
		return TAU_STATUS_OK;
	}
}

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

static int c_ui(tau_extension_context *ctx, const char *arguments_json,
				tau_extension_result *result, void *userdata) {
	const char *options[] = {"one", "two"};
	tau_extension_ui_request request;
	tau_extension_ui_response response;
	tau_error error;
	char text[128];
	bool confirmed = false;

	(void)arguments_json;
	(void)userdata;
	memset(&request, 0, sizeof(request));
	request.method = TAU_EXTENSION_UI_SELECT;
	request.title = "Pick";
	request.options = options;
	request.option_count = 2;
	memset(&response, 0, sizeof(response));
	memset(&error, 0, sizeof(error));
	if (tau_extension_context_ui(ctx, &request, &response, &error) != TAU_STATUS_OK) {
		free(response.value);
		return 1;
	}
	if (!response.cancelled && response.value != NULL) {
		(void)snprintf(text, sizeof(text), "%s:%d", response.value,
					   tau_extension_context_has_ui(ctx) ? 1 : 0);
	} else {
		(void)snprintf(text, sizeof(text), "cancelled:%d",
					   tau_extension_context_has_ui(ctx) ? 1 : 0);
	}
	free(response.value);

	memset(&request, 0, sizeof(request));
	request.method = TAU_EXTENSION_UI_CONFIRM;
	request.title = "Continue?";
	request.message = "Confirm";
	memset(&response, 0, sizeof(response));
	if (tau_extension_context_ui(ctx, &request, &response, &error) == TAU_STATUS_OK) {
		confirmed = !response.cancelled && response.confirmed;
	}
	free(response.value);

	memset(&request, 0, sizeof(request));
	request.method = TAU_EXTENSION_UI_NOTIFY;
	request.message = "hello";
	request.level = TAU_EXTENSION_UI_WARNING;
	(void)tau_extension_context_ui(ctx, &request, NULL, &error);
	{
		char with_confirm[160];

		(void)snprintf(with_confirm, sizeof(with_confirm), "%s:%c", text,
					   confirmed ? '1' : '0');
		return tau_extension_result_set_text(result, with_confirm,
											 strlen(with_confirm)) == TAU_STATUS_OK
				   ? 0
				   : 1;
	}
}

static int c_command(tau_extension_context *ctx, const char *args,
					 tau_extension_command_result *result, void *userdata) {
	const char *prefix = userdata != NULL ? (const char *)userdata : "cmd";
	const char *cwd = tau_extension_context_cwd(ctx);
	char prompt[256];
	int written;

	written = snprintf(prompt, sizeof(prompt), "%s:%s:%s", prefix, args,
					   cwd != NULL ? cwd : "");
	if (written < 0 || written >= (int)sizeof(prompt)) {
		return 1;
	}
	return tau_extension_command_result_set_prompt(result, prompt, (size_t)written) ==
				   TAU_STATUS_OK
			   ? 0
			   : 1;
}

static int c_command_error(tau_extension_context *ctx, const char *args,
						   tau_extension_command_result *result, void *userdata) {
	(void)ctx;
	(void)args;
	(void)userdata;
	(void)tau_extension_command_result_set_error(result, "command error",
												 strlen("command error"));
	return 1;
}

static int test_init(tau_extension_host *host, tau_error *error) {
	tau_extension_tool tools[] = {
		{TAU_EXTENSION_ABI_VERSION, "c_echo", "echo", "{\"type\":\"object\"}", c_echo, NULL},
		{TAU_EXTENSION_ABI_VERSION, "c_error", "error", "{\"type\":\"object\"}", c_error, NULL},
		{TAU_EXTENSION_ABI_VERSION, "c_meta", "meta", "{\"type\":\"object\"}", c_meta, NULL},
		{TAU_EXTENSION_ABI_VERSION, "c_cwd", "cwd", "{\"type\":\"object\"}", c_cwd, NULL},
		{TAU_EXTENSION_ABI_VERSION, "c_ui", "ui", "{\"type\":\"object\"}", c_ui, NULL},
	};
	tau_extension_command commands[] = {
		{TAU_EXTENSION_ABI_VERSION, "c_cmd", "first command", c_command, command_label_one},
		{TAU_EXTENSION_ABI_VERSION, "c_cmd", "second command", c_command, command_label_two},
		{TAU_EXTENSION_ABI_VERSION, "c_cmd_error", "failing command", c_command_error, NULL},
	};
	size_t i;

	for (i = 0; i < sizeof(tools) / sizeof(tools[0]); i++) {
		if (tau_extension_host_register_tool(host, &tools[i], error) != TAU_STATUS_OK) {
			return 1;
		}
	}
	for (i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
		if (tau_extension_host_register_command(host, &commands[i], error) !=
			TAU_STATUS_OK) {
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
	tau_extension_command command = {
		TAU_EXTENSION_ABI_VERSION, "rollback_cmd", "rollback command", c_command, NULL,
	};

	if (tau_extension_host_register_tool(host, &tool, error) != TAU_STATUS_OK) {
		return 1;
	}
	if (tau_extension_host_register_command(host, &command, error) != TAU_STATUS_OK) {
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
	tau_agent_tool agent_tools[5];
	size_t count = 0;
	tau_agent_tool_result result;
	tau_extension_tool invalid;
	tau_extension_command invalid_command;
	tau_extension_command_result *command_result;
	tau_error command_error;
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
	TAU_CHECK_INT_EQ(tau_extension_host_tool_count(host), 5);
	TAU_CHECK_STR_EQ(tau_extension_host_tool_at(host, 0)->name, "c_echo");
	TAU_CHECK_STR_EQ(tau_extension_host_tool_at(host, 0)->description, "echo");

	TAU_CHECK_INT_EQ(tau_extension_host_command_count(host), 3);
	TAU_CHECK_STR_EQ(tau_extension_host_command_at(host, 0)->name, "c_cmd");
	TAU_CHECK_STR_EQ(tau_extension_host_command_at(host, 1)->name, "c_cmd:2");
	TAU_CHECK_STR_EQ(tau_extension_host_command_at(host, 2)->name, "c_cmd_error");
	TAU_CHECK(tau_extension_host_find_command(host, "c_cmd:2") != NULL);
	TAU_CHECK(tau_extension_host_find_command(host, "missing") == NULL);
	{
		const char *command_args = NULL;
		const tau_extension_command *matched =
			tau_extension_host__match_command(host, "/c_cmd hello world", &command_args);

		TAU_CHECK(matched != NULL);
		TAU_CHECK_STR_EQ(matched->name, "c_cmd");
		TAU_CHECK_STR_EQ(command_args, "hello world");
		TAU_CHECK(tau_extension_host__match_command(host, "/missing", NULL) == NULL);
		TAU_CHECK(tau_extension_host__match_command(host, "/", NULL) == NULL);
		TAU_CHECK(tau_extension_host__match_command(host, "c_cmd", NULL) == NULL);
	}

	memset(&command_error, 0, sizeof(command_error));
	command_result = tau_extension_host_execute_command(host, "c_cmd", "hello", &command_error);
	TAU_CHECK(command_result != NULL);
	TAU_CHECK_STR_EQ(tau_extension_command_result_prompt(command_result),
					 "cmd:hello:/tmp/tau-ext-test");
	TAU_CHECK(tau_extension_command_result_error(command_result) == NULL);
	tau_extension_command_result_free(command_result);

	command_result = tau_extension_host_execute_command(host, "c_cmd:2", "bye", &command_error);
	TAU_CHECK(command_result != NULL);
	TAU_CHECK_STR_EQ(tau_extension_command_result_prompt(command_result),
					 "cmd2:bye:/tmp/tau-ext-test");
	tau_extension_command_result_free(command_result);

	command_result = tau_extension_host_execute_command(host, "c_cmd_error", "", &command_error);
	TAU_CHECK(command_result != NULL);
	TAU_CHECK_STR_EQ(tau_extension_command_result_error(command_result), "command error");
	TAU_CHECK(tau_extension_command_result_prompt(command_result) == NULL);
	tau_extension_command_result_free(command_result);

	memset(&command_error, 0, sizeof(command_error));
	TAU_CHECK(tau_extension_host_execute_command(host, "missing", "", &command_error) == NULL);
	TAU_CHECK(command_error.message[0] != '\0');

	TAU_CHECK_INT_EQ(tau_extension_host_append_agent_tools(host, agent_tools, 5, &count, NULL),
					 TAU_OK);
	TAU_CHECK_INT_EQ(count, 5);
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

	/* Without a backend, dialogs cancel and notifications are dropped. */
	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&agent_tools[4], "{}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "cancelled:0:0");
	tau_agent_tool_result_free(&result);

	{
		tau_extension_ui invalid_ui;
		tau_extension_ui ui;

		memset(&invalid_ui, 0, sizeof(invalid_ui));
		invalid_ui.abi_version = TAU_EXTENSION_UI_ABI_VERSION + 1;
		invalid_ui.request = fake_ui_request;
		TAU_CHECK_INT_EQ(tau_extension_host_set_ui(host, &invalid_ui, &error),
						 TAU_STATUS_INVALID);
		TAU_CHECK(error.message[0] != '\0');

		memset(&ui, 0, sizeof(ui));
		ui.abi_version = TAU_EXTENSION_UI_ABI_VERSION;
		ui.request = fake_ui_request;
		TAU_CHECK_INT_EQ(tau_extension_host_set_ui(host, &ui, &error), TAU_STATUS_OK);
	}

	ui_notify_calls = 0;
	ui_last_method = TAU_EXTENSION_UI_SELECT;
	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&agent_tools[4], "{}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "two:1:1");
	TAU_CHECK_INT_EQ(ui_notify_calls, 1);
	TAU_CHECK_INT_EQ(ui_last_method, TAU_EXTENSION_UI_NOTIFY);
	tau_agent_tool_result_free(&result);

	TAU_CHECK_INT_EQ(tau_extension_host_set_ui(host, NULL, &error), TAU_STATUS_OK);
	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&agent_tools[4], "{}", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "cancelled:0:0");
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

	memset(&invalid_command, 0, sizeof(invalid_command));
	invalid_command.abi_version = TAU_EXTENSION_ABI_VERSION + 1;
	invalid_command.name = "bad";
	invalid_command.execute = c_command;
	TAU_CHECK_INT_EQ(tau_extension_host_register_command(host, &invalid_command, &error),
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
	TAU_CHECK_INT_EQ(tau_extension_host_command_count(loaded), 0);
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
	TAU_CHECK_INT_EQ(tau_extension_host_command_count(loaded), 1);
	count = 0;
	TAU_CHECK_INT_EQ(tau_extension_host_append_agent_tools(loaded, agent_tools, 1, &count, NULL),
					 TAU_OK);
	TAU_CHECK_INT_EQ(count, 1);
	TAU_CHECK_STR_EQ(agent_tools[0].name, "c_shared_echo");
	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(call_tool(&agent_tools[0], "shared", &result), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "shared");
	tau_agent_tool_result_free(&result);
	TAU_CHECK_STR_EQ(tau_extension_host_command_at(loaded, 0)->name, "c_shared_cmd");
	command_result = tau_extension_host_execute_command(loaded, "c_shared_cmd", "ok",
														&command_error);
	TAU_CHECK(command_result != NULL);
	TAU_CHECK_STR_EQ(tau_extension_command_result_prompt(command_result), "shared:ok");
	tau_extension_command_result_free(command_result);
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
