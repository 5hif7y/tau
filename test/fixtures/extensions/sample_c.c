#include <tau/extension.h>

#include <string.h>

static int shared_echo(tau_extension_context *ctx, const char *arguments_json,
					   tau_extension_result *result, void *userdata) {
	(void)ctx;
	(void)userdata;
	return (int)tau_extension_result_set_text(result, arguments_json, strlen(arguments_json));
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

	return tau_extension_host_register_tool(host, &tool, error) == TAU_STATUS_OK ? 0 : 1;
}
