#include <tau/extension.h>

#include <stdio.h>
#include <string.h>

static int shared_echo(tau_extension_context *ctx, const char *arguments_json,
					   tau_extension_result *result, void *userdata) {
	(void)ctx;
	(void)userdata;
	return (int)tau_extension_result_set_text(result, arguments_json, strlen(arguments_json));
}

static int shared_command(tau_extension_context *ctx, const char *args,
						  tau_extension_command_result *result, void *userdata) {
	char prompt[128];
	int written;

	(void)ctx;
	(void)userdata;
	written = snprintf(prompt, sizeof(prompt), "shared:%s", args);
	if (written < 0 || written >= (int)sizeof(prompt)) {
		return 1;
	}
	return tau_extension_command_result_set_prompt(result, prompt, (size_t)written) ==
				   TAU_STATUS_OK
			   ? 0
			   : 1;
}

int tau_extension_init(tau_extension_host *host, tau_error *error) {
	tau_extension_tool tool = {
		TAU_EXTENSION_ABI_VERSION,
		"c_shared_echo",
		"Echo arguments from a shared C extension",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}}}",
		shared_echo,
		NULL,
	};
	tau_extension_command command = {
		TAU_EXTENSION_ABI_VERSION,
		"c_shared_cmd",
		"Shared C extension command",
		shared_command,
		NULL,
	};

	if (tau_extension_host_register_tool(host, &tool, error) != TAU_STATUS_OK) {
		return 1;
	}
	return tau_extension_host_register_command(host, &command, error) == TAU_STATUS_OK ? 0 : 1;
}
