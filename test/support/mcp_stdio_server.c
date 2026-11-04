#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "yyjson.h"

static bool env_flag(const char *name) {
	const char *value = getenv(name);

	return value != NULL && value[0] != '\0' && strcmp(value, "0") != 0;
}

static yyjson_mut_val *id_copy(yyjson_mut_doc *out, yyjson_val *request) {
	yyjson_val *id = yyjson_obj_get(request, "id");
	yyjson_mut_val *copy;

	if (id == NULL) {
		return NULL;
	}
	copy = yyjson_val_mut_copy(out, id);
	return copy;
}

static void send_response(yyjson_mut_doc *doc, yyjson_mut_val *root) {
	char *text;
	size_t len = 0;

	yyjson_mut_doc_set_root(doc, root);
	text = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &len);
	if (text != NULL) {
		(void)fwrite(text, 1, len, stdout);
		(void)fputc('\n', stdout);
		(void)fflush(stdout);
		free(text);
	}
	yyjson_mut_doc_free(doc);
}

static void send_result(yyjson_mut_doc *doc, yyjson_mut_val *root, yyjson_mut_val *result) {
	(void)yyjson_mut_obj_add_val(doc, root, "result", result);
	send_response(doc, root);
}

static void send_error(yyjson_mut_doc *doc, yyjson_mut_val *root, int code, const char *message) {
	yyjson_mut_val *error = yyjson_mut_obj(doc);

	if (error != NULL) {
		(void)yyjson_mut_obj_add_int(doc, error, "code", code);
		(void)yyjson_mut_obj_add_strcpy(doc, error, "message", message);
		(void)yyjson_mut_obj_add_val(doc, root, "error", error);
	}
	send_response(doc, root);
}

static yyjson_mut_val *new_response_doc(yyjson_mut_doc **out, yyjson_mut_val **root,
										yyjson_val *request) {
	yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
	yyjson_mut_val *object;
	yyjson_mut_val *id;

	if (doc == NULL) {
		return NULL;
	}
	object = yyjson_mut_obj(doc);
	id = id_copy(doc, request);
	if (object == NULL || id == NULL ||
		!yyjson_mut_obj_add_strcpy(doc, object, "jsonrpc", "2.0") ||
		!yyjson_mut_obj_add_val(doc, object, "id", id)) {
		yyjson_mut_doc_free(doc);
		return NULL;
	}
	*out = doc;
	*root = object;
	return object;
}

static void add_tool(yyjson_mut_doc *doc, yyjson_mut_val *array, const char *name,
					 const char *description, const char *schema) {
	yyjson_mut_val *tool = yyjson_mut_obj(doc);
	char *schema_copy = strdup(schema);
	yyjson_doc *parsed = schema_copy != NULL
						 ? yyjson_read_opts(schema_copy, strlen(schema_copy), YYJSON_READ_NOFLAG,
											NULL, NULL)
						 : NULL;

	free(schema_copy);
	if (tool == NULL || parsed == NULL) {
		yyjson_doc_free(parsed);
		return;
	}
	(void)yyjson_mut_obj_add_strcpy(doc, tool, "name", name);
	(void)yyjson_mut_obj_add_strcpy(doc, tool, "description", description);
	(void)yyjson_mut_obj_add_val(doc, tool, "inputSchema",
								 yyjson_val_mut_copy(doc, yyjson_doc_get_root(parsed)));
	(void)yyjson_mut_arr_append(array, tool);
	yyjson_doc_free(parsed);
}

static void handle_initialize(yyjson_doc *doc, yyjson_mut_doc *out, yyjson_mut_val *root) {
	yyjson_val *params = yyjson_obj_get(doc == NULL ? NULL : yyjson_doc_get_root(doc), "params");
	yyjson_val *requested = yyjson_obj_get(params, "protocolVersion");
	const char *version = yyjson_is_str(requested) ? yyjson_get_str(requested) : "2025-03-26";
	yyjson_mut_val *result = yyjson_mut_obj(out);
	yyjson_mut_val *capabilities = yyjson_mut_obj(out);
	yyjson_mut_val *info = yyjson_mut_obj(out);

	if (env_flag("MCP_FIXTURE_FAIL_INIT")) {
		send_error(out, root, -32000, "fixture initialize failure");
		return;
	}
	if (env_flag("MCP_FIXTURE_ANNOUNCE")) {
		fprintf(stderr, "mcp fixture ready\n");
		fflush(stderr);
	}
	if (result == NULL || capabilities == NULL || info == NULL) {
		send_error(out, root, -32603, "fixture allocation failure");
		return;
	}
	if (!env_flag("MCP_FIXTURE_NO_TOOLS")) {
		yyjson_mut_val *tools = yyjson_mut_obj(out);

		if (tools != NULL) {
			(void)yyjson_mut_obj_add_bool(out, tools, "listChanged", false);
			(void)yyjson_mut_obj_add_val(out, capabilities, "tools", tools);
		}
	}
	if (!env_flag("MCP_FIXTURE_NO_RESOURCES")) {
		yyjson_mut_val *resources = yyjson_mut_obj(out);

		if (resources != NULL) {
			(void)yyjson_mut_obj_add_bool(out, resources, "subscribe", false);
			(void)yyjson_mut_obj_add_bool(out, resources, "listChanged", false);
			(void)yyjson_mut_obj_add_val(out, capabilities, "resources", resources);
		}
	}
	(void)yyjson_mut_obj_add_strcpy(out, info, "name", "fixture");
	(void)yyjson_mut_obj_add_strcpy(out, info, "version", "1.0.0");
	(void)yyjson_mut_obj_add_strcpy(out, result, "protocolVersion", version);
	(void)yyjson_mut_obj_add_val(out, result, "capabilities", capabilities);
	(void)yyjson_mut_obj_add_val(out, result, "serverInfo", info);
	send_result(out, root, result);
}

static void handle_tools_list(yyjson_mut_doc *out, yyjson_mut_val *root, yyjson_val *request) {
	yyjson_val *params = yyjson_obj_get(request, "params");
	yyjson_val *cursor_value = yyjson_obj_get(params, "cursor");
	const char *cursor = yyjson_is_str(cursor_value) ? yyjson_get_str(cursor_value) : NULL;
	yyjson_mut_val *result = yyjson_mut_obj(out);
	yyjson_mut_val *tools = yyjson_mut_arr(out);
	const char *schema = "{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
						 "\"additionalProperties\":false}";

	if (env_flag("MCP_FIXTURE_NO_TOOLS")) {
		send_error(out, root, -32601, "tools are disabled");
		return;
	}
	if (result == NULL || tools == NULL) {
		send_error(out, root, -32603, "fixture allocation failure");
		return;
	}
	if (cursor == NULL) {
		add_tool(out, tools, "echo", "Echo text", schema);
		add_tool(out, tools, "image", "Return an image", schema);
		add_tool(out, tools, "structured", "Return structured content", schema);
		add_tool(out, tools, "anything", "Return an unsupported content block", schema);
		add_tool(out, tools, "secret", "Hidden tool", schema);
		if (env_flag("MCP_FIXTURE_BAD_SCHEMA")) {
			add_tool(out, tools, "bad-schema", "Bad schema", "{\"type\":\"string\"}");
		}
		(void)yyjson_mut_obj_add_strcpy(out, result, "nextCursor", "page2");
	} else if (strcmp(cursor, "page2") == 0) {
		add_tool(out, tools, "fail", "Report an MCP tool error", schema);
		add_tool(out, tools, "noargs", "Return a plain value", schema);
		add_tool(out, tools, "info", "Return the working directory and label", schema);
		if (env_flag("MCP_FIXTURE_ODD_NAMES")) {
			add_tool(out, tools, "odd.name", "Odd dot", schema);
			add_tool(out, tools, "odd/name", "Odd slash", schema);
		}
	} else {
		send_error(out, root, -32602, "unknown cursor");
		return;
	}
	(void)yyjson_mut_obj_add_val(out, result, "tools", tools);
	send_result(out, root, result);
}

static void add_text_content(yyjson_mut_doc *out, yyjson_mut_val *content, const char *type,
							 const char *text) {
	yyjson_mut_val *block = yyjson_mut_obj(out);

	if (block != NULL) {
		(void)yyjson_mut_obj_add_strcpy(out, block, "type", type);
		(void)yyjson_mut_obj_add_strcpy(out, block, "text", text);
		(void)yyjson_mut_arr_append(content, block);
	}
}

static void handle_tool_call(yyjson_mut_doc *out, yyjson_mut_val *root, yyjson_val *request) {
	yyjson_val *params = yyjson_obj_get(request, "params");
	yyjson_val *name_value = yyjson_obj_get(params, "name");
	yyjson_val *arguments = yyjson_obj_get(params, "arguments");
	const char *name = yyjson_is_str(name_value) ? yyjson_get_str(name_value) : "";
	yyjson_mut_val *result = yyjson_mut_obj(out);
	yyjson_mut_val *content = yyjson_mut_arr(out);

	if (result == NULL || content == NULL) {
		send_error(out, root, -32603, "fixture allocation failure");
		return;
	}
	if (strcmp(name, "echo") == 0) {
		const char *text = yyjson_get_str(yyjson_obj_get(arguments, "text"));
		char *joined = NULL;
		size_t len = strlen(text != NULL ? text : "");

		joined = (char *)malloc(len + 7);
		if (joined == NULL) {
			send_error(out, root, -32603, "fixture allocation failure");
			return;
		}
		(void)snprintf(joined, len + 7, "echo: %s", text != NULL ? text : "");
		add_text_content(out, content, "text", joined);
		free(joined);
	} else if (strcmp(name, "image") == 0) {
		yyjson_mut_val *block = yyjson_mut_obj(out);

		if (block != NULL) {
			(void)yyjson_mut_obj_add_strcpy(out, block, "type", "image");
			(void)yyjson_mut_obj_add_strcpy(out, block, "data",
											"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNgYGD4DwABBAEAHnOcQAAAAABJRU5ErkJggg==");
			(void)yyjson_mut_obj_add_strcpy(out, block, "mimeType", "image/png");
			(void)yyjson_mut_arr_append(content, block);
		}
	} else if (strcmp(name, "structured") == 0) {
		yyjson_mut_val *structured = yyjson_mut_obj(out);

		if (structured != NULL) {
			(void)yyjson_mut_obj_add_bool(out, structured, "ok", true);
			(void)yyjson_mut_obj_add_int(out, structured, "value", 42);
			(void)yyjson_mut_obj_add_val(out, result, "structuredContent", structured);
		}
	} else if (strcmp(name, "anything") == 0) {
		yyjson_mut_val *block = yyjson_mut_obj(out);

		if (block != NULL) {
			(void)yyjson_mut_obj_add_strcpy(out, block, "type", "mystery");
			(void)yyjson_mut_arr_append(content, block);
		}
	} else if (strcmp(name, "fail") == 0) {
		add_text_content(out, content, "text", "boom");
		(void)yyjson_mut_obj_add_bool(out, result, "isError", true);
	} else if (strcmp(name, "secret") == 0) {
		add_text_content(out, content, "text", "secret");
	} else if (strcmp(name, "noargs") == 0) {
		add_text_content(out, content, "text", "plain");
	} else if (strcmp(name, "odd.name") == 0) {
		add_text_content(out, content, "text", "odd dot");
	} else if (strcmp(name, "odd/name") == 0) {
		add_text_content(out, content, "text", "odd slash");
	} else if (strcmp(name, "info") == 0) {
		char cwd[4096];
		const char *label = getenv("MCP_FIXTURE_LABEL");
		char *text;

		if (getcwd(cwd, sizeof(cwd)) == NULL) {
			(void)snprintf(cwd, sizeof(cwd), "?");
		}
		text = (char *)malloc(strlen(cwd) + strlen(label != NULL ? label : "") + 16);
		if (text == NULL) {
			send_error(out, root, -32603, "fixture allocation failure");
			return;
		}
		(void)snprintf(text, strlen(cwd) + strlen(label != NULL ? label : "") + 16,
					   "cwd=%s;label=%s", cwd, label != NULL ? label : "");
		add_text_content(out, content, "text", text);
		free(text);
	} else {
		send_error(out, root, -32602, "unknown tool");
		return;
	}
	(void)yyjson_mut_obj_add_val(out, result, "content", content);
	send_result(out, root, result);
}

static void add_resource(yyjson_mut_doc *out, yyjson_mut_val *array, const char *uri,
						 const char *name, const char *mime) {
	yyjson_mut_val *resource = yyjson_mut_obj(out);

	if (resource != NULL) {
		(void)yyjson_mut_obj_add_strcpy(out, resource, "uri", uri);
		(void)yyjson_mut_obj_add_strcpy(out, resource, "name", name);
		(void)yyjson_mut_obj_add_strcpy(out, resource, "mimeType", mime);
		(void)yyjson_mut_arr_append(array, resource);
	}
}

static void handle_resources_list(yyjson_mut_doc *out, yyjson_mut_val *root,
								  yyjson_val *request) {
	yyjson_val *params = yyjson_obj_get(request, "params");
	yyjson_val *cursor_value = yyjson_obj_get(params, "cursor");
	const char *cursor = yyjson_is_str(cursor_value) ? yyjson_get_str(cursor_value) : NULL;
	yyjson_mut_val *result = yyjson_mut_obj(out);
	yyjson_mut_val *resources = yyjson_mut_arr(out);

	if (env_flag("MCP_FIXTURE_NO_RESOURCES")) {
		send_error(out, root, -32601, "resources are disabled");
		return;
	}
	if (result == NULL || resources == NULL) {
		send_error(out, root, -32603, "fixture allocation failure");
		return;
	}
	if (cursor == NULL) {
		add_resource(out, resources, "file:///hello.txt", "hello", "text/plain");
		(void)yyjson_mut_obj_add_strcpy(out, result, "nextCursor", "resources2");
	} else if (strcmp(cursor, "resources2") == 0) {
		add_resource(out, resources, "file:///image.png", "image", "image/png");
	} else {
		send_error(out, root, -32602, "unknown cursor");
		return;
	}
	(void)yyjson_mut_obj_add_val(out, result, "resources", resources);
	send_result(out, root, result);
}

static void handle_templates_list(yyjson_mut_doc *out, yyjson_mut_val *root) {
	yyjson_mut_val *result = yyjson_mut_obj(out);
	yyjson_mut_val *templates = yyjson_mut_arr(out);
	yyjson_mut_val *item = yyjson_mut_obj(out);

	if (result == NULL || templates == NULL || item == NULL) {
		send_error(out, root, -32603, "fixture allocation failure");
		return;
	}
	(void)yyjson_mut_obj_add_strcpy(out, item, "uriTemplate", "file:///{path}");
	(void)yyjson_mut_obj_add_strcpy(out, item, "name", "file");
	(void)yyjson_mut_obj_add_strcpy(out, item, "description", "Read a file");
	(void)yyjson_mut_arr_append(templates, item);
	(void)yyjson_mut_obj_add_val(out, result, "resourceTemplates", templates);
	send_result(out, root, result);
}

static void handle_resource_read(yyjson_mut_doc *out, yyjson_mut_val *root,
								 yyjson_val *request) {
	yyjson_val *params = yyjson_obj_get(request, "params");
	yyjson_val *uri_value = yyjson_obj_get(params, "uri");
	const char *uri = yyjson_is_str(uri_value) ? yyjson_get_str(uri_value) : "";
	yyjson_mut_val *result = yyjson_mut_obj(out);
	yyjson_mut_val *contents = yyjson_mut_arr(out);
	yyjson_mut_val *item = yyjson_mut_obj(out);

	if (result == NULL || contents == NULL || item == NULL) {
		send_error(out, root, -32603, "fixture allocation failure");
		return;
	}
	if (strcmp(uri, "file:///missing") == 0) {
		send_error(out, root, -32002, "resource not found");
		return;
	}
	(void)yyjson_mut_obj_add_strcpy(out, item, "uri", uri);
	if (strcmp(uri, "file:///image.png") == 0) {
		(void)yyjson_mut_obj_add_strcpy(out, item, "mimeType", "image/png");
		(void)yyjson_mut_obj_add_strcpy(out, item, "blob",
										"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNgYGD4DwABBAEAHnOcQAAAAABJRU5ErkJggg==");
	} else {
		(void)yyjson_mut_obj_add_strcpy(out, item, "mimeType", "text/plain");
		(void)yyjson_mut_obj_add_strcpy(out, item, "text", "hello resource");
	}
	(void)yyjson_mut_arr_append(contents, item);
	(void)yyjson_mut_obj_add_val(out, result, "contents", contents);
	send_result(out, root, result);
}

static void handle_request(yyjson_doc *doc) {
	yyjson_val *request = doc != NULL ? yyjson_doc_get_root(doc) : NULL;
	yyjson_val *method_value = yyjson_obj_get(request, "method");
	yyjson_val *id = yyjson_obj_get(request, "id");
	const char *method = yyjson_is_str(method_value) ? yyjson_get_str(method_value) : "";
	yyjson_mut_doc *out = NULL;
	yyjson_mut_val *root = NULL;
	yyjson_mut_val *result;

	if (request == NULL || !yyjson_is_obj(request) || id == NULL ||
		yyjson_is_null(id)) {
		return;
	}
	if (new_response_doc(&out, &root, request) == NULL) {
		return;
	}
	if (strcmp(method, "initialize") == 0) {
		handle_initialize(doc, out, root);
		return;
	}
	if (strcmp(method, "ping") == 0) {
		result = yyjson_mut_obj(out);
		if (result != NULL) {
			send_result(out, root, result);
		} else {
			yyjson_mut_doc_free(out);
		}
		return;
	}
	if (strcmp(method, "tools/list") == 0) {
		handle_tools_list(out, root, request);
		return;
	}
	if (strcmp(method, "tools/call") == 0) {
		handle_tool_call(out, root, request);
		return;
	}
	if (strcmp(method, "resources/list") == 0) {
		handle_resources_list(out, root, request);
		return;
	}
	if (strcmp(method, "resources/templates/list") == 0) {
		handle_templates_list(out, root);
		return;
	}
	if (strcmp(method, "resources/read") == 0) {
		handle_resource_read(out, root, request);
		return;
	}
	send_error(out, root, -32601, "method not found");
}

int main(void) {
	char *line = NULL;
	size_t capacity = 0;
	ssize_t length;

	(void)signal(SIGPIPE, SIG_IGN);
	while ((length = getline(&line, &capacity, stdin)) >= 0) {
		yyjson_doc *doc;

		while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r')) {
			line[--length] = '\0';
		}
		if (length == 0) {
			continue;
		}
		doc = yyjson_read_opts(line, (size_t)length, YYJSON_READ_NOFLAG, NULL, NULL);
		if (doc != NULL) {
			handle_request(doc);
			yyjson_doc_free(doc);
		}
	}
	free(line);
	return 0;
}
