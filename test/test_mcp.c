#include "core/err.h"
#include "mcp/mcp.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "support/test_server.h"
#include "tau/client.h"
#include "test.h"

#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef TAU_TEST_MCP_STDIO_SERVER
#error "TAU_TEST_MCP_STDIO_SERVER must name the stdio fixture"
#endif

typedef struct {
	char messages[4096];
	size_t len;
} warn_log;

static void capture_warning(const char *message, void *ctx) {
	warn_log *log = (warn_log *)ctx;
	size_t remaining = sizeof(log->messages) - log->len;

	if (message == NULL || remaining <= 1) {
		return;
	}
	(void)snprintf(log->messages + log->len, remaining, "%s\n", message);
	log->len = strlen(log->messages);
}

static void write_text(const char *path, const char *text) {
	tau_err err;

	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_fs_write_file(path, text, strlen(text), &err), TAU_OK);
}

static void write_format(const char *path, const char *format, ...) {
	char buffer[8192];
	va_list args;
	int length;

	va_start(args, format);
	length = vsnprintf(buffer, sizeof(buffer), format, args);
	va_end(args);
	TAU_CHECK(length > 0 && (size_t)length < sizeof(buffer));
	if (length > 0 && (size_t)length < sizeof(buffer)) {
		write_text(path, buffer);
	}
}

static tau_agent_tool *find_tool(tau_agent_tool *tools, size_t count, const char *name) {
	size_t i;

	for (i = 0; i < count; i++) {
		if (tools[i].name != NULL && strcmp(tools[i].name, name) == 0) {
			return &tools[i];
		}
	}
	return NULL;
}

static void call_tool(tau_agent_tool *tool, const char *arguments, int expected_rc,
					  tau_agent_tool_result *result) {
	tau_agent_tool_call call;
	tau_err err;
	int rc;

	memset(&call, 0, sizeof(call));
	call.id = "call-test";
	call.name = tool->name;
	call.arguments_json = arguments;
	tau_agent_tool_result_init(result);
	tau_err_clear(&err);
	rc = tool->execute(NULL, &call, result, tool->userdata, &err);
	TAU_CHECK_INT_EQ(rc, expected_rc);
	if (expected_rc != TAU_OK) {
		TAU_CHECK(err.message[0] != '\0');
	}
}

static bool result_has_image(const tau_agent_tool_result *result, const char *mime) {
	size_t i;

	for (i = 0; i < result->part_len; i++) {
		if (result->parts[i].type == TAU_AI_CONTENT_IMAGE &&
			result->parts[i].mime_type != NULL &&
			strcmp(result->parts[i].mime_type, mime) == 0 && result->parts[i].data_len != 0) {
			return true;
		}
	}
	return false;
}

static void test_stdio_basic(const char *dir) {
	char config_path[512];
	tau_mcp_manager *manager = NULL;
	tau_agent_tool *tools;
	size_t tool_count;
	size_t capacity;
	tau_err err;
	warn_log warnings;

	memset(&warnings, 0, sizeof(warnings));
	{
		char subdir[1024];
		tau_err subdir_err;

		(void)snprintf(subdir, sizeof(subdir), "%s/sub", dir);
		tau_err_clear(&subdir_err);
		TAU_CHECK_INT_EQ(tau_fs_mkdir_p(subdir, &subdir_err), TAU_OK);
	}
	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-basic.json", dir);
	write_format(config_path,
				 "{\"mcpServers\":{\"alpha\":{\"command\":\"%s\",\"cwd\":\"sub\","
				 "\"env\":{\"MCP_FIXTURE_LABEL\":\"basic\"}}}}",
				 TAU_TEST_MCP_STDIO_SERVER);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, capture_warning, &warnings,
											  &manager, &err),
					 TAU_OK);
	TAU_CHECK(manager != NULL);
	if (manager == NULL) {
		fprintf(stderr, "test_mcp: load failed: %s\n", err.message);
		return;
	}
	capacity = tau_mcp_manager_tool_count(manager);
	TAU_CHECK_INT_EQ(capacity, 11);
	tools = (tau_agent_tool *)calloc(capacity, sizeof(*tools));
	TAU_CHECK(tools != NULL);
	if (tools == NULL) {
		tau_mcp_manager_free(manager);
		return;
	}
	tool_count = 0;
	TAU_CHECK_INT_EQ(tau_mcp_manager_append_agent_tools(manager, tools, capacity, &tool_count,
														&err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tool_count, capacity);
	TAU_CHECK(find_tool(tools, tool_count, "mcp__alpha__echo") != NULL);
	TAU_CHECK(find_tool(tools, tool_count, "mcp__alpha__image") != NULL);
	TAU_CHECK(find_tool(tools, tool_count, "mcp__alpha__structured") != NULL);
	TAU_CHECK(find_tool(tools, tool_count, "mcp__alpha__fail") != NULL);
	TAU_CHECK(find_tool(tools, tool_count, "mcp__alpha__anything") != NULL);
	TAU_CHECK(find_tool(tools, tool_count, "mcp__alpha__noargs") != NULL);
	TAU_CHECK(find_tool(tools, tool_count, "mcp__alpha__info") != NULL);
	TAU_CHECK(find_tool(tools, tool_count, "list_mcp_resources") != NULL);
	TAU_CHECK(find_tool(tools, tool_count, "list_mcp_resource_templates") != NULL);
	TAU_CHECK(find_tool(tools, tool_count, "read_mcp_resource") != NULL);

	{
		tau_agent_tool_result result;

		call_tool(find_tool(tools, tool_count, "mcp__alpha__echo"), "{\"text\":\"hello\"}",
				  TAU_OK, &result);
		TAU_CHECK_STR_EQ(result.text, "echo: hello");
		TAU_CHECK_INT_EQ(result.is_error, 0);
		tau_agent_tool_result_free(&result);
	}
	{
		tau_agent_tool_result result;

		call_tool(find_tool(tools, tool_count, "mcp__alpha__image"), "{}", TAU_OK, &result);
		TAU_CHECK(result_has_image(&result, "image/png"));
		tau_agent_tool_result_free(&result);
	}
	{
		tau_agent_tool_result result;

		call_tool(find_tool(tools, tool_count, "mcp__alpha__structured"), "{}", TAU_OK,
				  &result);
		TAU_CHECK(result.text != NULL && strstr(result.text, "\"value\"") != NULL);
		TAU_CHECK(result.text != NULL && strstr(result.text, "42") != NULL);
		tau_agent_tool_result_free(&result);
	}
	{
		tau_agent_tool_result result;

		call_tool(find_tool(tools, tool_count, "mcp__alpha__fail"), "{}", TAU_OK, &result);
		TAU_CHECK(result.is_error);
		TAU_CHECK_STR_EQ(result.text, "boom");
		tau_agent_tool_result_free(&result);
	}
	{
		tau_agent_tool_result result;

		call_tool(find_tool(tools, tool_count, "mcp__alpha__anything"), "{}", TAU_OK, &result);
		TAU_CHECK(result.text != NULL && strstr(result.text, "unsupported MCP content") != NULL);
		tau_agent_tool_result_free(&result);
	}
	{
		tau_agent_tool_result result;
		char expected[2048];
		char subdir[1024];

		(void)snprintf(subdir, sizeof(subdir), "%s/sub", dir);
		(void)snprintf(expected, sizeof(expected), "cwd=%s;label=basic", subdir);
		call_tool(find_tool(tools, tool_count, "mcp__alpha__info"), "{}", TAU_OK, &result);
		TAU_CHECK_STR_EQ(result.text, expected);
		tau_agent_tool_result_free(&result);
	}
	{
		tau_agent_tool_result result;

		call_tool(find_tool(tools, tool_count, "list_mcp_resources"), "{\"server\":\"alpha\"}",
				  TAU_OK, &result);
		TAU_CHECK(result.text != NULL && strstr(result.text, "file:///hello.txt") != NULL);
		TAU_CHECK(result.text != NULL && strstr(result.text, "nextCursor") != NULL);
		tau_agent_tool_result_free(&result);
	}
	{
		tau_agent_tool_result result;

		call_tool(find_tool(tools, tool_count, "list_mcp_resources"),
				  "{\"server\":\"alpha\",\"cursor\":\"resources2\"}", TAU_OK, &result);
		TAU_CHECK(result.text != NULL && strstr(result.text, "file:///image.png") != NULL);
		tau_agent_tool_result_free(&result);
	}
	{
		tau_agent_tool_result result;

		call_tool(find_tool(tools, tool_count, "list_mcp_resources"), "{}", TAU_OK, &result);
		TAU_CHECK(result.text != NULL && strstr(result.text, "file:///hello.txt") != NULL);
		TAU_CHECK(result.text != NULL && strstr(result.text, "file:///image.png") != NULL);
		TAU_CHECK(result.text != NULL && strstr(result.text, "errors") != NULL);
		tau_agent_tool_result_free(&result);
	}
	{
		tau_agent_tool_result result;

		call_tool(find_tool(tools, tool_count, "list_mcp_resource_templates"), "{}", TAU_OK,
				  &result);
		TAU_CHECK(result.text != NULL && strstr(result.text, "file:///{path}") != NULL);
		tau_agent_tool_result_free(&result);
	}
	{
		tau_agent_tool_result result;

		call_tool(find_tool(tools, tool_count, "read_mcp_resource"),
				  "{\"server\":\"alpha\",\"uri\":\"file:///hello.txt\"}", TAU_OK, &result);
		TAU_CHECK_STR_EQ(result.text, "hello resource");
		tau_agent_tool_result_free(&result);
	}
	{
		tau_agent_tool_result result;

		call_tool(find_tool(tools, tool_count, "read_mcp_resource"),
				  "{\"server\":\"alpha\",\"uri\":\"file:///image.png\"}", TAU_OK, &result);
		TAU_CHECK(result_has_image(&result, "image/png"));
		tau_agent_tool_result_free(&result);
	}
	{
		tau_agent_tool_result result;

		call_tool(find_tool(tools, tool_count, "read_mcp_resource"),
				  "{\"server\":\"alpha\",\"uri\":\"file:///missing\"}", TAU_ERR_PROVIDER,
				  &result);
		tau_agent_tool_result_free(&result);
	}
	free(tools);
	tau_mcp_manager_free(manager);
	TAU_CHECK(warnings.messages[0] == '\0');
}

static void test_hidden_and_invalid(const char *dir) {
	char config_path[512];
	tau_mcp_manager *manager = NULL;
	tau_agent_tool *tools;
	size_t capacity;
	size_t tool_count = 0;
	tau_err err;

	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-hidden.json", dir);
	write_format(config_path,
				 "{\"mcpServers\":{\"alpha\":{\"command\":\"%s\",\"env\":{\"MCP_FIXTURE_NO_RESOURCES\":\"1\"},"
				 "\"toolExposure\":{\"secret\":\"hidden\",\"im*\":\"hidden\"}}}}",
				 TAU_TEST_MCP_STDIO_SERVER);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, NULL, NULL, &manager, &err),
					 TAU_OK);
	if (manager != NULL) {
		capacity = tau_mcp_manager_tool_count(manager);
		TAU_CHECK_INT_EQ(capacity, 6);
		tools = (tau_agent_tool *)calloc(capacity == 0 ? 1 : capacity, sizeof(*tools));
		TAU_CHECK(tools != NULL);
		if (tools != NULL) {
			TAU_CHECK_INT_EQ(tau_mcp_manager_append_agent_tools(manager, tools, capacity,
																&tool_count, &err),
							 TAU_OK);
			TAU_CHECK_INT_EQ(tool_count, 6);
			TAU_CHECK(find_tool(tools, tool_count, "mcp__alpha__secret") == NULL);
			TAU_CHECK(find_tool(tools, tool_count, "mcp__alpha__image") == NULL);
			TAU_CHECK(find_tool(tools, tool_count, "mcp__alpha__echo") != NULL);
			free(tools);
		}
		tau_mcp_manager_free(manager);
		manager = NULL;
	}

	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-hidden-all.json", dir);
	write_format(config_path,
				 "{\"mcpServers\":{\"alpha\":{\"command\":\"%s\",\"exposure\":\"hidden\","
				 "\"env\":{\"MCP_FIXTURE_NO_RESOURCES\":\"1\"}}}}",
				 TAU_TEST_MCP_STDIO_SERVER);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, NULL, NULL, &manager, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_mcp_manager_tool_count(manager), 0);
	tau_mcp_manager_free(manager);

	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-bad-json.json", dir);
	write_text(config_path, "{\"mcpServers\":");
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, NULL, NULL, &manager, &err),
					 TAU_ERR_JSON);
	TAU_CHECK(manager == NULL);

	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-sse.json", dir);
	write_text(config_path,
			   "{\"mcpServers\":{\"old\":{\"type\":\"sse\",\"url\":\"http://127.0.0.1:1/\"}}}");
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, NULL, NULL, &manager, &err),
					 TAU_ERR_INVALID);

	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-names.json", dir);
	write_text(config_path,
			   "{\"mcpServers\":{\"a-b\":{\"command\":\"/bin/true\"},"
			   "\"a_b\":{\"command\":\"/bin/true\"}}}");
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, NULL, NULL, &manager, &err),
					 TAU_ERR_INVALID);

	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-empty.json", dir);
	write_text(config_path, "{}");
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, NULL, NULL, &manager, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_mcp_manager_tool_count(manager), 0);
	tau_mcp_manager_free(manager);
	manager = NULL;

	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-bad-schema.json", dir);
	write_format(config_path,
				 "{\"mcpServers\":{\"alpha\":{\"command\":\"%s\","
				 "\"env\":{\"MCP_FIXTURE_NO_RESOURCES\":\"1\","
				 "\"MCP_FIXTURE_BAD_SCHEMA\":\"1\"}}}}",
				 TAU_TEST_MCP_STDIO_SERVER);
	{
		warn_log warnings;

		memset(&warnings, 0, sizeof(warnings));
		tau_err_clear(&err);
		TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, capture_warning, &warnings,
												  &manager, &err),
						 TAU_OK);
		TAU_CHECK_INT_EQ(tau_mcp_manager_tool_count(manager), 0);
		TAU_CHECK(strstr(warnings.messages, "inputSchema") != NULL);
		tau_mcp_manager_free(manager);
		manager = NULL;
	}

	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-bad-header.json", dir);
	(void)setenv("MCP_BAD_HEADER", "first\nsecond", 1);
	write_format(config_path,
				 "{\"mcpServers\":{\"http\":{\"url\":\"http://127.0.0.1:1/mcp\","
				 "\"headers\":{\"X-Bad\":\"${MCP_BAD_HEADER}\"}}}}");
	{
		warn_log warnings;

		memset(&warnings, 0, sizeof(warnings));
		tau_err_clear(&err);
		TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, capture_warning, &warnings,
												  &manager, &err),
						 TAU_OK);
		TAU_CHECK_INT_EQ(tau_mcp_manager_tool_count(manager), 0);
		TAU_CHECK(strstr(warnings.messages, "newline") != NULL);
		tau_mcp_manager_free(manager);
		manager = NULL;
	}

	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-invalid-name.json", dir);
	write_text(config_path,
			   "{\"mcpServers\":{\"bad.name\":{\"command\":\"/bin/true\"}}}");
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, NULL, NULL, &manager, &err),
					 TAU_ERR_INVALID);
}

static void test_tool_name_sanitizing(const char *dir) {
	char config_path[512];
	tau_mcp_manager *manager = NULL;
	tau_agent_tool *tools;
	size_t capacity;
	size_t tool_count = 0;
	tau_agent_tool *dot = NULL;
	tau_agent_tool *slash = NULL;
	size_t i;
	tau_err err;

	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-odd-names.json", dir);
	write_format(config_path,
				 "{\"mcpServers\":{\"alpha\":{\"command\":\"%s\","
				 "\"env\":{\"MCP_FIXTURE_NO_RESOURCES\":\"1\","
				 "\"MCP_FIXTURE_ODD_NAMES\":\"1\"}}}}",
				 TAU_TEST_MCP_STDIO_SERVER);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, NULL, NULL, &manager, &err),
					 TAU_OK);
	capacity = tau_mcp_manager_tool_count(manager);
	TAU_CHECK_INT_EQ(capacity, 10);
	tools = (tau_agent_tool *)calloc(capacity == 0 ? 1 : capacity, sizeof(*tools));
	TAU_CHECK(tools != NULL);
	if (tools != NULL) {
		TAU_CHECK_INT_EQ(tau_mcp_manager_append_agent_tools(manager, tools, capacity,
															&tool_count, &err),
						 TAU_OK);
		for (i = 0; i < tool_count; i++) {
			if (tools[i].name != NULL &&
				strncmp(tools[i].name, "mcp__alpha__odd_name", strlen("mcp__alpha__odd_name")) == 0) {
				if (dot == NULL) {
					dot = &tools[i];
				} else {
					slash = &tools[i];
				}
			}
		}
		TAU_CHECK(dot != NULL);
		TAU_CHECK(slash != NULL);
		if (dot != NULL && slash != NULL) {
			tau_agent_tool_result result;

			TAU_CHECK(strlen(dot->name) <= 64);
			TAU_CHECK(strlen(slash->name) <= 64);
			TAU_CHECK(strcmp(dot->name, slash->name) != 0);
			call_tool(dot, "{}", TAU_OK, &result);
			TAU_CHECK_STR_EQ(result.text, "odd dot");
			tau_agent_tool_result_free(&result);
			call_tool(slash, "{}", TAU_OK, &result);
			TAU_CHECK_STR_EQ(result.text, "odd slash");
			tau_agent_tool_result_free(&result);
		}
		free(tools);
	}
	tau_mcp_manager_free(manager);
}

static void test_merge_and_trust(const char *dir) {
	tau_str agent_dir;
	tau_str project_dir;
	tau_str global_config;
	tau_str project_config;
	tau_mcp_manager *manager = NULL;
	tau_err err;

	tau_str_init(&agent_dir);
	tau_str_init(&project_dir);
	tau_str_init(&global_config);
	tau_str_init(&project_config);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_path_join(&agent_dir, dir, "agent", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project_dir, dir, ".pi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&global_config, agent_dir.data, "mcp.json", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project_config, project_dir.data, "mcp.json", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(agent_dir.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(project_dir.data, &err), TAU_OK);
	write_format(global_config.data,
				 "{\"mcpServers\":{\"shared\":{\"command\":\"%s\"}}}",
				 TAU_TEST_MCP_STDIO_SERVER);
	write_format(project_config.data,
				 "{\"mcpServers\":{\"shared\":{\"enabled\":false},"
				 "\"project\":{\"command\":\"%s\",\"env\":{\"MCP_FIXTURE_NO_RESOURCES\":\"1\"}}}}",
				 TAU_TEST_MCP_STDIO_SERVER);

	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load(dir, agent_dir.data, false, false, NULL, NULL,
										  &manager, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_mcp_manager_tool_count(manager), 11);
	tau_mcp_manager_free(manager);
	manager = NULL;

	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load(dir, agent_dir.data, true, false, NULL, NULL,
										  &manager, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_mcp_manager_tool_count(manager), 8);
	tau_mcp_manager_free(manager);
	manager = NULL;

	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load(dir, agent_dir.data, false, true, NULL, NULL,
										  &manager, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_mcp_manager_tool_count(manager), 0);
	tau_mcp_manager_free(manager);
	tau_str_free(&project_config);
	tau_str_free(&global_config);
	tau_str_free(&project_dir);
	tau_str_free(&agent_dir);
}

static void test_http_json(const char *dir) {
	const char *init_body =
		"{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2025-03-26\","
		"\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"http\",\"version\":\"1\"}}}";
	const char *list_body =
		"{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"tools\":[{\"name\":\"ping\","
		"\"description\":\"Ping\",\"inputSchema\":{\"type\":\"object\"}}]}}";
	const char *call_body =
		"{\"jsonrpc\":\"2.0\",\"id\":3,\"result\":{\"content\":[{\"type\":\"text\","
		"\"text\":\"pong\"}]}}";
	tau_test_response responses[5];
	tau_test_server *server = NULL;
	char config_path[512];
	char url[256];
	tau_mcp_manager *manager = NULL;
	tau_agent_tool *tools;
	size_t capacity;
	size_t tool_count = 0;
	tau_err err;
	warn_log warnings;

	memset(&warnings, 0, sizeof(warnings));
	memset(responses, 0, sizeof(responses));
	responses[0].status = 200;
	responses[0].content_type = "application/json";
	responses[0].body = init_body;
	responses[0].body_len = strlen(init_body);
	responses[0].headers = "Mcp-Session-Id: session-abc\r\n";
	responses[1].status = 202;
	responses[1].content_type = "text/plain";
	responses[2].status = 200;
	responses[2].content_type = "application/json";
	responses[2].body = list_body;
	responses[2].body_len = strlen(list_body);
	responses[3].status = 200;
	responses[3].content_type = "application/json";
	responses[3].body = call_body;
	responses[3].body_len = strlen(call_body);
	responses[4].status = 200;
	responses[4].content_type = "text/plain";
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_test_server_start_sequence(&server, responses, 5, &err), TAU_OK);
	if (server == NULL) {
		return;
	}
	(void)snprintf(url, sizeof(url), "http://127.0.0.1:%u/mcp",
				   (unsigned)tau_test_server_port(server));
	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-http.json", dir);
	write_format(config_path,
				 "{\"mcpServers\":{\"http\":{\"type\":\"http\",\"url\":\"%s\","
				 "\"headers\":{\"X-Test\":\"${MCP_TEST_TOKEN}\","
				 "\"X-Command\":\"!printf cmd-token\"}}}}",
				 url);
	(void)setenv("MCP_TEST_TOKEN", "token-123", 1);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, capture_warning, &warnings,
										  &manager, &err),
					 TAU_OK);
	TAU_CHECK(warnings.messages[0] == '\0');
	if (manager == NULL) {
		fprintf(stderr, "test_mcp: HTTP load failed: %s\n", err.message);
		tau_test_server_stop(server);
		return;
	}
	capacity = tau_mcp_manager_tool_count(manager);
	TAU_CHECK_INT_EQ(capacity, 1);
	tools = (tau_agent_tool *)calloc(capacity == 0 ? 1 : capacity, sizeof(*tools));
	TAU_CHECK(tools != NULL);
	if (tools != NULL) {
		TAU_CHECK_INT_EQ(tau_mcp_manager_append_agent_tools(manager, tools, capacity,
													&tool_count, &err),
						 TAU_OK);
		TAU_CHECK_INT_EQ(tool_count, 1);
		if (tool_count != 0) {
			tau_agent_tool_result result;

			call_tool(&tools[0], "{}", TAU_OK, &result);
			TAU_CHECK_STR_EQ(result.text, "pong");
			tau_agent_tool_result_free(&result);
		}
		free(tools);
	}
	TAU_CHECK(strstr(tau_test_server_last_headers(server), "Mcp-Session-Id: session-abc") != NULL);
	TAU_CHECK(strstr(tau_test_server_last_headers(server), "MCP-Protocol-Version: 2025-03-26") != NULL);
	TAU_CHECK(strstr(tau_test_server_last_headers(server), "X-Test: token-123") != NULL);
	TAU_CHECK(strstr(tau_test_server_last_headers(server), "X-Command: cmd-token") != NULL);
	TAU_CHECK(strstr(tau_test_server_last_headers(server), "Accept: application/json") != NULL);
	tau_mcp_manager_free(manager);
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 5);
	TAU_CHECK_STR_EQ(tau_test_server_last_method(server), "DELETE");
	tau_test_server_stop(server);
}

static void test_http_sse(const char *dir) {
	const char *init_body =
		"event: message\n"
		"data: {\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2025-03-26\","
		"\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"sse\",\"version\":\"1\"}}}\n\n";
	const char *list_body =
		"event: message\n"
		"data: {\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"tools\":[{\"name\":\"ping\","
		"\"description\":\"Ping\",\"inputSchema\":{\"type\":\"object\"}}]}}\n\n";
	tau_test_response responses[4];
	tau_test_server *server = NULL;
	char config_path[512];
	char url[256];
	tau_mcp_manager *manager = NULL;
	tau_err err;

	memset(responses, 0, sizeof(responses));
	responses[0].status = 200;
	responses[0].content_type = "text/event-stream";
	responses[0].body = init_body;
	responses[0].body_len = strlen(init_body);
	responses[0].headers = "Mcp-Session-Id: sse-session\r\n";
	responses[1].status = 202;
	responses[1].content_type = "text/plain";
	responses[2].status = 200;
	responses[2].content_type = NULL;
	responses[2].body = list_body;
	responses[2].body_len = strlen(list_body);
	responses[3].status = 200;
	responses[3].content_type = "text/plain";
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_test_server_start_sequence(&server, responses, 4, &err), TAU_OK);
	if (server == NULL) {
		return;
	}
	(void)snprintf(url, sizeof(url), "http://127.0.0.1:%u/mcp",
				   (unsigned)tau_test_server_port(server));
	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-sse-http.json", dir);
	write_format(config_path,
				 "{\"mcpServers\":{\"sse\":{\"url\":\"%s\"}}}",
				 url);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_mcp_manager_load_file(dir, config_path, NULL, NULL, &manager, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_mcp_manager_tool_count(manager), 1);
	TAU_CHECK(strstr(tau_test_server_last_headers(server), "Mcp-Session-Id: sse-session") != NULL);
	tau_mcp_manager_free(manager);
	TAU_CHECK_STR_EQ(tau_test_server_last_method(server), "DELETE");
	tau_test_server_stop(server);
}

typedef struct {
	int calls;
	bool saw_tool;
	bool saw_tool_result;
	tau_client_tool_call call;
} embedded_state;

static int embedded_provider(void *userdata, const char *request_json,
							 tau_client_provider_response *response, tau_error *error) {
	embedded_state *state = (embedded_state *)userdata;

	(void)error;
	state->calls++;
	if (request_json != NULL && strstr(request_json, "mcp__alpha__echo") != NULL) {
		state->saw_tool = true;
	}
	if (request_json != NULL && strstr(request_json, "echo: embedded") != NULL) {
		state->saw_tool_result = true;
	}
	if (state->calls == 1) {
		state->call.id = "call-embedded";
		state->call.name = "mcp__alpha__echo";
		state->call.arguments_json = "{\"text\":\"embedded\"}";
		response->tool_calls = &state->call;
		response->tool_call_count = 1;
		response->stop_reason = "tool_use";
	} else {
		response->text = "embedded mcp done";
		response->stop_reason = "stop";
	}
	return 0;
}

static void test_embedded(const char *dir) {
	char config_path[512];
	tau_client_config config;
	tau_client *client;
	tau_error error;
	embedded_state state;
	tau_client_message message;

	memset(&state, 0, sizeof(state));
	(void)snprintf(config_path, sizeof(config_path), "%s/mcp-embedded.json", dir);
	write_format(config_path,
				 "{\"mcpServers\":{\"alpha\":{\"command\":\"%s\","
				 "\"env\":{\"MCP_FIXTURE_NO_RESOURCES\":\"1\"}}}}",
				 TAU_TEST_MCP_STDIO_SERVER);
	memset(&config, 0, sizeof(config));
	config.model = "custom/test";
	config.cwd = dir;
	config.provider_fn = embedded_provider;
	config.provider_ctx = &state;
	config.tools = "mcp__alpha__echo";
	config.mcp_config_path = config_path;
	client = tau_client_new(&config, &error);
	TAU_CHECK(client != NULL);
	if (client == NULL) {
		fprintf(stderr, "test_mcp: embedded new failed: %s\n", error.message);
		return;
	}
	TAU_CHECK_INT_EQ(tau_client_prompt(client, "use mcp", &error), TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(state.calls, 2);
	TAU_CHECK(state.saw_tool);
	TAU_CHECK(state.saw_tool_result);
	TAU_CHECK_STR_EQ(tau_client_last_text(client), "embedded mcp done");
	TAU_CHECK_INT_EQ(tau_client_message_count(client), 4);
	TAU_CHECK_INT_EQ(tau_client_message_at(client, 2, &message, &error), TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(message.role, TAU_CLIENT_ROLE_TOOL_RESULT);
	TAU_CHECK(message.content_count >= 1);
	tau_client_free(client);
}

int main(void) {
	char dir[] = "/tmp/tau-mcp-XXXXXX";
	char path[512];
	tau_str real_dir;
	tau_err err;

	tau_str_init(&real_dir);
	if (mkdtemp(dir) == NULL) {
		fprintf(stderr, "test_mcp: mkdtemp failed\n");
		return 1;
	}
	tau_err_clear(&err);
	if (tau_path_canonical(dir, &real_dir, &err) != TAU_OK) {
		fprintf(stderr, "test_mcp: canonical path failed: %s\n", err.message);
		return 1;
	}
	test_stdio_basic(real_dir.data);
	test_hidden_and_invalid(real_dir.data);
	test_tool_name_sanitizing(real_dir.data);
	test_merge_and_trust(real_dir.data);

	test_http_json(real_dir.data);
	test_http_sse(real_dir.data);

	test_embedded(real_dir.data);
	(void)snprintf(path, sizeof(path), "%s/.pi/mcp.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/.pi", real_dir.data);
	(void)rmdir(path);
	(void)snprintf(path, sizeof(path), "%s/agent/mcp.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/agent", real_dir.data);
	(void)rmdir(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-basic.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-hidden.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-hidden-all.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-bad-json.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-sse.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-names.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-invalid-name.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-http.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-sse-http.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-odd-names.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-empty.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-bad-schema.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-bad-header.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/mcp-embedded.json", real_dir.data);
	(void)unlink(path);
	(void)snprintf(path, sizeof(path), "%s/sub", real_dir.data);
	(void)rmdir(path);
	(void)rmdir(real_dir.data);
	tau_str_free(&real_dir);
	TAU_TEST_REPORT("test_mcp");
}
