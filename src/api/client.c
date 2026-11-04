#include "tau/client.h"

#include "agent/agent.h"
#include "ai/auth.h"
#include "ai/faux.h"
#include "ai/model.h"
#include "ai/provider.h"
#include "coding/events.h"
#include "coding/image.h"
#include "coding/resources.h"
#include "coding/session.h"
#include "coding/tools.h"
#include "core/err.h"
#include "core/str.h"
#include "mcp/mcp.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "platform/proc.h"
#include "platform/time.h"

#include "yyjson.h"

#include <stdlib.h>
#include <string.h>

struct tau_client {
	tau_ai_provider faux_provider;
	tau_ai_provider custom_provider;
	tau_ai_faux faux;
	tau_ai_auth auth;
	const tau_ai_provider *provider;
	const tau_ai_model *model_info;
	tau_client_provider_fn provider_fn;
	void *provider_ctx;
	tau_str provider_id;
	tau_str model_id;
	tau_str base_url;
	tau_str cwd;
	tau_str system_prompt;
	tau_str last_text;
	tau_str message_text;
	tau_coding_tools tools;
	tau_agent_tool *tool_list;
	size_t tool_count;
	size_t tool_capacity;
	tau_mcp_manager *mcp;
	tau_session *session;
	tau_agent *agent;
	tau_client_event_cb on_event;
	void *event_ctx;
	tau_err error;
	bool failed;
	bool prompting;
};

static void public_error_clear(tau_error *error) {
	if (error != NULL) {
		error->code = TAU_STATUS_OK;
		error->message[0] = '\0';
	}
}

static tau_status status_from_code(tau_err_code code) {
	switch (code) {
	case TAU_OK:
		return TAU_STATUS_OK;
	case TAU_ERR_INVALID:
		return TAU_STATUS_INVALID;
	case TAU_ERR_NOMEM:
		return TAU_STATUS_NOMEM;
	case TAU_ERR_IO:
		return TAU_STATUS_IO;
	case TAU_ERR_JSON:
		return TAU_STATUS_JSON;
	case TAU_ERR_UTF8:
		return TAU_STATUS_UTF8;
	case TAU_ERR_PARSE:
		return TAU_STATUS_PARSE;
	case TAU_ERR_STATE:
		return TAU_STATUS_STATE;
	case TAU_ERR_PROVIDER:
		return TAU_STATUS_PROVIDER;
	case TAU_ERR_CANCELED:
		return TAU_STATUS_CANCELED;
	case TAU_ERR_TIMEOUT:
		return TAU_STATUS_TIMEOUT;
	case TAU_ERR_AGAIN:
		return TAU_STATUS_AGAIN;
	case TAU_ERR_UNSUPPORTED:
		return TAU_STATUS_UNSUPPORTED;
	}
	return TAU_STATUS_STATE;
}

static void public_error_set(tau_error *error, tau_status code, const char *message) {
	if (error == NULL) {
		return;
	}
	error->code = code;
	if (message == NULL) {
		error->message[0] = '\0';
		return;
	}
	{
		size_t len = strlen(message);
		size_t cap = sizeof(error->message) - 1;

		if (len > cap) {
			len = cap;
		}
		memcpy(error->message, message, len);
		error->message[len] = '\0';
	}
}

static void public_error_from_internal(tau_error *error, const tau_err *err,
									   const char *fallback) {
	tau_status status;

	if (err != NULL && err->code != TAU_OK) {
		status = status_from_code(err->code);
	} else {
		status = TAU_STATUS_STATE;
	}
	public_error_set(error, status,
					 err != NULL && err->message[0] != '\0' ? err->message : fallback);
}

static int resolve_client_cwd(const char *cwd, tau_str *out, tau_err *err) {
	tau_str expanded;
	tau_str process_cwd;
	int rc;

	tau_str_init(&expanded);
	tau_str_init(&process_cwd);
	if (cwd == NULL || cwd[0] == '\0') {
		rc = tau_proc_cwd(out, err);
		goto done;
	}
	rc = tau_path_expand_tilde(cwd, &expanded, err);
	if (rc == TAU_OK && tau_path_is_absolute(tau_str_cstr(&expanded))) {
		rc = tau_str_set(out, expanded.data, expanded.len, err);
	} else if (rc == TAU_OK) {
		rc = tau_proc_cwd(&process_cwd, err);
		if (rc == TAU_OK) {
			rc = tau_path_join(out, tau_str_cstr(&process_cwd), tau_str_cstr(&expanded), err);
		}
	}
done:
	tau_str_free(&expanded);
	tau_str_free(&process_cwd);
	return rc;
}

static int resolve_session_path(const char *path, const char *cwd, tau_str *out,
								tau_err *err) {
	tau_str expanded;
	int rc;

	tau_str_init(&expanded);
	rc = tau_path_expand_tilde(path, &expanded, err);
	if (rc == TAU_OK) {
		if (tau_path_is_absolute(tau_str_cstr(&expanded))) {
			rc = tau_str_set(out, expanded.data, expanded.len, err);
		} else {
			rc = tau_path_join(out, cwd, tau_str_cstr(&expanded), err);
		}
	}
	tau_str_free(&expanded);
	return rc;
}

static int open_session(tau_client *client, const tau_client_config *config, tau_err *err) {
	tau_str path;
	int rc;

	tau_str_init(&path);
	if (config->session_path == NULL || config->session_path[0] == '\0') {
		return tau_session_new(tau_str_cstr(&client->cwd), NULL, &client->session, err);
	}
	rc = resolve_session_path(config->session_path, tau_str_cstr(&client->cwd), &path, err);
	if (rc != TAU_OK) {
		tau_str_free(&path);
		return rc;
	}
	if (tau_fs_exists(tau_str_cstr(&path))) {
		rc = tau_session_open(tau_str_cstr(&path), &client->session, err);
		if (rc == TAU_OK && client->session != NULL &&
			strcmp(tau_session_cwd(client->session), tau_str_cstr(&client->cwd)) != 0) {
			tau_err_set(err, TAU_ERR_INVALID, "client",
						"existing session cwd does not match the client cwd");
			tau_session_free(client->session);
			client->session = NULL;
			rc = TAU_ERR_INVALID;
		}
	} else {
		rc = tau_session_new(tau_str_cstr(&client->cwd), tau_str_cstr(&path),
							 &client->session, err);
	}
	tau_str_free(&path);
	return rc;
}

static int extract_text(const tau_ai_message *message, tau_str *out, tau_err *err) {
	size_t i;

	for (i = 0; message != NULL && i < message->content_len; i++) {
		const tau_ai_content *content = &message->content[i];
		int rc;

		if (content->type != TAU_AI_CONTENT_TEXT || content->text == NULL) {
			continue;
		}
		rc = tau_str_append(out, content->text, content->text_len, err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	return TAU_OK;
}

static tau_client_role client_role(tau_ai_role role) {
	switch (role) {
	case TAU_AI_ROLE_SYSTEM:
		return TAU_CLIENT_ROLE_SYSTEM;
	case TAU_AI_ROLE_USER:
		return TAU_CLIENT_ROLE_USER;
	case TAU_AI_ROLE_ASSISTANT:
		return TAU_CLIENT_ROLE_ASSISTANT;
	case TAU_AI_ROLE_TOOL_RESULT:
		return TAU_CLIENT_ROLE_TOOL_RESULT;
	}
	return TAU_CLIENT_ROLE_UNKNOWN;
}

static void client_image_options(const tau_client *client, tau_image_resize_options *options) {
	tau_image_resize_options_init(options);
	if (client->model_info == NULL) {
		return;
	}
	if (client->model_info->image_max_width != 0) {
		options->max_width = client->model_info->image_max_width;
	}
	if (client->model_info->image_max_height != 0) {
		options->max_height = client->model_info->image_max_height;
	}
	if (client->model_info->image_max_bytes != 0) {
		options->max_bytes = client->model_info->image_max_bytes;
	}
	if (client->model_info->image_jpeg_quality != 0) {
		options->jpeg_quality = client->model_info->image_jpeg_quality;
	}
}

static int client_append_hint(tau_str *hints, const char *hint, tau_err *err) {
	if (hint == NULL || hint[0] == '\0') {
		return TAU_OK;
	}
	if (hints->len != 0) {
		int rc = tau_str_append_cstr(hints, "\n", err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	return tau_str_append_cstr(hints, hint, err);
}

static int client_build_message(tau_client *client, const char *text,
								const tau_client_image *images, size_t image_count,
								tau_ai_message *message, tau_err *err) {
	tau_image_resize_options options;
	tau_ai_content *text_content;
	tau_str hints;
	size_t i;
	int rc;

	if (image_count != 0 && images == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "client", "images must not be NULL");
		return TAU_ERR_INVALID;
	}
	tau_ai_message_init(message, TAU_AI_ROLE_USER, (int64_t)tau_wall_ms());
	text_content = tau_ai_message_add(message, TAU_AI_CONTENT_TEXT, err);
	if (text_content == NULL) {
		tau_ai_message_free(message);
		return err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	rc = tau_ai_content_set_text(text_content, text != NULL ? text : "",
								 text != NULL ? strlen(text) : 0, err);
	if (rc != TAU_OK) {
		tau_ai_message_free(message);
		return rc;
	}
	if (image_count == 0) {
		return TAU_OK;
	}

	client_image_options(client, &options);
	tau_str_init(&hints);
	for (i = 0; i < image_count; i++) {
		const tau_client_image *image = &images[i];
		tau_image_result processed;
		tau_ai_content *content;

		if (image->mime_type == NULL || image->data == NULL || image->data_len == 0) {
			tau_err_set(err, TAU_ERR_INVALID, "client",
						"image mime type, data and length are required");
			rc = TAU_ERR_INVALID;
			break;
		}
		tau_image_result_init(&processed);
		rc = tau_image_process(image->data, image->data_len, image->mime_type, &options,
							   &processed, err);
		if (rc != TAU_OK) {
			tau_str omitted;
			int hint_rc;

			if (rc == TAU_ERR_NOMEM) {
				break;
			}
			tau_str_init(&omitted);
			hint_rc = tau_str_append_cstr(&omitted, "[Image omitted: ", err);
			if (hint_rc == TAU_OK) {
				hint_rc = tau_str_append_cstr(
					&omitted, err != NULL ? err->message : "invalid image", err);
			}
			if (hint_rc == TAU_OK) {
				hint_rc = tau_str_append_cstr(&omitted, "]", err);
			}
			if (hint_rc == TAU_OK) {
				hint_rc = client_append_hint(&hints, omitted.data, err);
			}
			tau_str_free(&omitted);
			if (hint_rc != TAU_OK) {
				rc = hint_rc;
				break;
			}
			tau_err_clear(err);
			rc = TAU_OK;
			continue;
		}
		content = tau_ai_message_add(message, TAU_AI_CONTENT_IMAGE, err);
		if (content == NULL) {
			rc = err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
		} else {
			rc = tau_ai_content_set_image(content, processed.mime_type, processed.data,
										  processed.data_len, err);
		}
		if (rc == TAU_OK) {
			rc = client_append_hint(&hints, processed.hint, err);
		}
		tau_image_result_free(&processed);
		if (rc != TAU_OK) {
			break;
		}
	}
	if (rc == TAU_OK && hints.len != 0) {
		tau_str combined;

		tau_str_init(&combined);
		if (text_content->text_len != 0) {
			rc = tau_str_append(&combined, text_content->text, text_content->text_len, err);
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(&combined, "\n\n", err);
			}
		}
		if (rc == TAU_OK) {
			rc = tau_str_append(&combined, hints.data, hints.len, err);
		}
		if (rc == TAU_OK) {
			rc = tau_ai_content_set_text(text_content, combined.data != NULL ? combined.data : "",
										 combined.len, err);
		}
		tau_str_free(&combined);
	}
	tau_str_free(&hints);
	if (rc != TAU_OK) {
		tau_ai_message_free(message);
	}
	return rc;
}

static tau_status client_queue_common(tau_client *client, const char *text,
									  const tau_client_image *images, size_t image_count,
									  bool follow_up, tau_error *error) {
	tau_ai_message message;
	tau_err err;
	int rc;

	public_error_clear(error);
	if (client == NULL || (text == NULL && image_count == 0)) {
		public_error_set(error, TAU_STATUS_INVALID, "client and text or images are required");
		return TAU_STATUS_INVALID;
	}
	if (image_count != 0 && images == NULL) {
		public_error_set(error, TAU_STATUS_INVALID, "images must not be NULL");
		return TAU_STATUS_INVALID;
	}
	memset(&message, 0, sizeof(message));
	tau_err_clear(&err);
	rc = client_build_message(client, text, images, image_count, &message, &err);
	if (rc == TAU_OK) {
		rc = follow_up ? tau_agent_follow_up(client->agent, &message, &err)
					   : tau_agent_steer(client->agent, &message, &err);
	}
	tau_ai_message_free(&message);
	if (rc != TAU_OK) {
		if (err.code == TAU_OK) {
			tau_err_set(&err, (tau_err_code)rc, "client", "failed to queue message");
		}
		client->error = err;
		public_error_from_internal(error, &err,
								   follow_up ? "failed to queue follow-up"
											 : "failed to queue steering message");
		return status_from_code((tau_err_code)rc);
	}
	return TAU_STATUS_OK;
}

static void client_event_cb(const tau_agent_event *event, void *ctx) {
	tau_client *client = (tau_client *)ctx;
	tau_err err;
	int rc;

	if (client == NULL || event == NULL) {
		return;
	}
	if (event->type == TAU_AGENT_EVENT_MESSAGE_END && event->message != NULL) {
		tau_err_clear(&err);
		rc = tau_session_append_message(client->session, event->message, NULL, &err);
		if (rc != TAU_OK && !client->failed) {
			client->failed = true;
			client->error = err;
		}
	}
	if (client->on_event != NULL) {
		tau_str json;

		tau_str_init(&json);
		tau_err_clear(&err);
		rc = tau_agent_event_to_json(event, &json, &err);
		if (rc == TAU_OK) {
			tau_client_event public_event;

			public_event.type = tau_agent_event_type_name(event->type);
			public_event.json = tau_str_cstr(&json);
			client->on_event(&public_event, client->event_ctx);
		} else if (!client->failed) {
			client->failed = true;
			client->error = err;
		}
		tau_str_free(&json);
	}
}

void tau_client_free(tau_client *client) {
	if (client == NULL) {
		return;
	}
	tau_agent_free(client->agent);
	tau_session_free(client->session);
	free(client->tool_list);
	tau_mcp_manager_free(client->mcp);
	tau_coding_tools_free(&client->tools);
	tau_ai_faux_free(&client->faux);
	tau_ai_auth_free(&client->auth);
	tau_str_free(&client->provider_id);
	tau_str_free(&client->model_id);
	tau_str_free(&client->base_url);
	tau_str_free(&client->cwd);
	tau_str_free(&client->system_prompt);
	tau_str_free(&client->last_text);
	tau_str_free(&client->message_text);
	free(client);
}

static tau_ai_stop_reason custom_stop_reason(const char *name, size_t tool_call_count) {
	if (name == NULL) {
		return tool_call_count != 0 ? TAU_AI_STOP_TOOL_USE : TAU_AI_STOP_STOP;
	}
	if (strcmp(name, "tool_use") == 0 || strcmp(name, "tool_call") == 0) {
		return TAU_AI_STOP_TOOL_USE;
	}
	if (strcmp(name, "length") == 0) {
		return TAU_AI_STOP_LENGTH;
	}
	if (strcmp(name, "error") == 0) {
		return TAU_AI_STOP_ERROR;
	}
	return TAU_AI_STOP_STOP;
}

static int request_add_str(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key,
						   const char *value, tau_err *err) {
	if (!yyjson_mut_obj_add_strcpy(doc, obj, key, value != NULL ? value : "")) {
		tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory building provider request");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int request_add_messages(yyjson_mut_doc *doc, yyjson_mut_val *root,
								const tau_ai_message *messages, size_t count, tau_err *err) {
	yyjson_mut_val *array = yyjson_mut_arr(doc);
	size_t i;

	if (array == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory building provider request");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < count; i++) {
		tau_str json;
		yyjson_doc *parsed;
		yyjson_val *value;
		yyjson_mut_val *copy;
		int rc;

		tau_str_init(&json);
		rc = tau_session_message_to_json(&messages[i], &json, err);
		if (rc != TAU_OK) {
			tau_str_free(&json);
			return rc;
		}
		parsed = yyjson_read(json.data, json.len, YYJSON_READ_NOFLAG);
		tau_str_free(&json);
		if (parsed == NULL) {
			tau_err_set(err, TAU_ERR_JSON, "client", "failed to parse provider message");
			return TAU_ERR_JSON;
		}
		value = yyjson_doc_get_root(parsed);
		copy = value != NULL ? yyjson_val_mut_copy(doc, value) : NULL;
		yyjson_doc_free(parsed);
		if (copy == NULL || !yyjson_mut_arr_append(array, copy)) {
			tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory building provider request");
			return TAU_ERR_NOMEM;
		}
	}
	if (!yyjson_mut_obj_add_val(doc, root, "messages", array)) {
		tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory building provider request");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int request_add_tools(yyjson_mut_doc *doc, yyjson_mut_val *root,
							 const tau_ai_tool *tools, size_t count, tau_err *err) {
	yyjson_mut_val *array = yyjson_mut_arr(doc);
	size_t i;

	if (array == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory building provider request");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < count; i++) {
		yyjson_mut_val *tool = yyjson_mut_obj(doc);
		yyjson_mut_val *parameters = NULL;
		const char *parameters_json =
			tools[i].parameters_json != NULL && tools[i].parameters_json[0] != '\0'
				? tools[i].parameters_json
				: "{}";
		yyjson_doc *parsed = yyjson_read(parameters_json, strlen(parameters_json),
										 YYJSON_READ_NOFLAG);

		if (tool == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory building provider request");
			return TAU_ERR_NOMEM;
		}
		if (parsed != NULL) {
			yyjson_val *value = yyjson_doc_get_root(parsed);
			parameters = value != NULL ? yyjson_val_mut_copy(doc, value) : NULL;
			yyjson_doc_free(parsed);
		}
		if (parameters == NULL) {
			parameters = yyjson_mut_obj(doc);
		}
		if (parameters == NULL ||
			!yyjson_mut_obj_add_strcpy(doc, tool, "name",
									   tools[i].name != NULL ? tools[i].name : "") ||
			!yyjson_mut_obj_add_strcpy(doc, tool, "description",
									   tools[i].description != NULL ? tools[i].description : "") ||
			!yyjson_mut_obj_add_val(doc, tool, "parameters", parameters) ||
			!yyjson_mut_arr_append(array, tool)) {
			tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory building provider request");
			return TAU_ERR_NOMEM;
		}
	}
	if (!yyjson_mut_obj_add_val(doc, root, "tools", array)) {
		tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory building provider request");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int client_request_json(const tau_client *client, const tau_ai_request *request,
							   tau_str *out, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	char *json;
	size_t len = 0;
	int rc;

	doc = yyjson_mut_doc_new(NULL);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory building provider request");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	if (root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory building provider request");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	rc = request_add_str(doc, root, "provider", request->provider, err);
	if (rc == TAU_OK) {
		rc = request_add_str(doc, root, "model", request->model, err);
	}
	if (rc == TAU_OK) {
		rc = request_add_str(doc, root, "systemPrompt", request->system_prompt, err);
	}
	if (rc == TAU_OK) {
		rc = request_add_str(doc, root, "baseUrl",
							 client->base_url.len != 0 ? client->base_url.data : "", err);
	}
	if (rc == TAU_OK) {
		rc = request_add_str(doc, root, "apiKey", request->api_key, err);
	}
	if (rc == TAU_OK && !yyjson_mut_obj_add_uint(doc, root, "maxTokens", request->max_tokens)) {
		tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory building provider request");
		rc = TAU_ERR_NOMEM;
	}
	if (rc == TAU_OK && request->has_temperature &&
		!yyjson_mut_obj_add_real(doc, root, "temperature", request->temperature)) {
		tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory building provider request");
		rc = TAU_ERR_NOMEM;
	}
	if (rc == TAU_OK) {
		rc = request_add_str(doc, root, "thinkingLevel", request->thinking_level, err);
	}
	if (rc == TAU_OK) {
		rc = request_add_messages(doc, root, request->messages, request->message_len, err);
	}
	if (rc == TAU_OK) {
		rc = request_add_tools(doc, root, request->tools, request->tool_len, err);
	}
	if (rc == TAU_OK) {
		json = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &len);
		if (json == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "client", "out of memory serializing provider request");
			rc = TAU_ERR_NOMEM;
		} else {
			rc = tau_str_set(out, json, len, err);
			free(json);
		}
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

typedef struct {
	tau_ai_event_cb on_event;
	void *ctx;
	tau_ai_message *partial;
	tau_ai_content *text_content;
	tau_str text;
	bool started;
} custom_emit_state;

static int custom_emit_text(void *userdata, const char *text, size_t len, tau_error *error) {
	custom_emit_state *emit = (custom_emit_state *)userdata;
	tau_ai_event event;
	tau_err emit_err;
	int rc;

	if (emit == NULL || emit->text_content == NULL) {
		return 0;
	}
	tau_err_clear(&emit_err);
	rc = tau_str_append(&emit->text, text != NULL ? text : "", len, &emit_err);
	if (rc == TAU_OK) {
		rc = tau_ai_content_set_text(emit->text_content, emit->text.data, emit->text.len,
									 &emit_err);
	}
	if (rc != TAU_OK) {
		public_error_from_internal(error, &emit_err, "out of memory streaming provider text");
		return 1;
	}
	if (!emit->started) {
		memset(&event, 0, sizeof(event));
		event.type = TAU_AI_EVENT_TEXT_START;
		event.content_index = 0;
		event.partial = emit->partial;
		emit->on_event(&event, emit->ctx);
		emit->started = true;
	}
	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_TEXT_DELTA;
	event.content_index = 0;
	event.delta = text;
	event.delta_len = len;
	event.partial = emit->partial;
	emit->on_event(&event, emit->ctx);
	return 0;
}

static int client_custom_stream(void *state, const tau_ai_request *request, const char *base_url,
								tau_ai_event_cb on_event, void *ctx, tau_err *err) {
	tau_client *client = (tau_client *)state;
	tau_client_provider_response response;
	tau_error public_error;
	tau_ai_message message;
	tau_ai_message partial;
	tau_ai_event event;
	custom_emit_state emit;
	tau_str request_json;
	const char *final_text;
	size_t final_len;
	size_t i;
	int rc;

	(void)base_url;
	memset(&response, 0, sizeof(response));
	public_error_clear(&public_error);
	tau_str_init(&request_json);
	rc = client_request_json(client, request, &request_json, err);
	if (rc != TAU_OK) {
		tau_str_free(&request_json);
		return rc;
	}
	memset(&emit, 0, sizeof(emit));
	tau_ai_message_init(&partial, TAU_AI_ROLE_ASSISTANT, (int64_t)tau_wall_ms());
	emit.on_event = on_event;
	emit.ctx = ctx;
	emit.partial = &partial;
	emit.text_content = tau_ai_message_add(&partial, TAU_AI_CONTENT_TEXT, err);
	if (emit.text_content == NULL) {
		tau_str_free(&request_json);
		tau_ai_message_free(&partial);
		return err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	rc = tau_ai_content_set_text(emit.text_content, "", 0, err);
	if (rc != TAU_OK) {
		tau_str_free(&request_json);
		tau_ai_message_free(&partial);
		return rc;
	}
	tau_str_init(&emit.text);
	response.emit_text = custom_emit_text;
	response.emit_ctx = &emit;
	if (client->provider_fn(client->provider_ctx,
							request_json.data != NULL ? request_json.data : "", &response,
							&public_error) != 0) {
		tau_str_free(&request_json);
		tau_ai_message_free(&partial);
		tau_str_free(&emit.text);
		tau_err_set(err, TAU_ERR_PROVIDER, "client", "%s",
					public_error.message[0] != '\0' ? public_error.message
													: "custom provider failed");
		return TAU_ERR_PROVIDER;
	}
	tau_str_free(&request_json);
	if (response.tool_call_count != 0 && response.tool_calls == NULL) {
		tau_ai_message_free(&partial);
		tau_str_free(&emit.text);
		tau_err_set(err, TAU_ERR_PROVIDER, "client", "custom provider returned no tool calls");
		return TAU_ERR_PROVIDER;
	}
	if (emit.started) {
		memset(&event, 0, sizeof(event));
		event.type = TAU_AI_EVENT_TEXT_END;
		event.content_index = 0;
		event.text = emit.text.data;
		event.text_len = emit.text.len;
		event.delta = emit.text.data;
		event.delta_len = emit.text.len;
		event.partial = &partial;
		on_event(&event, ctx);
	}

	tau_ai_message_init(&message, TAU_AI_ROLE_ASSISTANT, (int64_t)tau_wall_ms());
	rc = tau_ai_message_set_meta(&message, request->provider, request->model, err);
	final_text = response.text;
	final_len = response.text != NULL ? strlen(response.text) : 0;
	if (final_len == 0 && emit.text.len != 0) {
		final_text = emit.text.data;
		final_len = emit.text.len;
	}
	if (rc == TAU_OK && final_text != NULL && final_len != 0) {
		tau_ai_content *content = tau_ai_message_add(&message, TAU_AI_CONTENT_TEXT, err);

		if (content == NULL) {
			rc = err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
		} else {
			rc = tau_ai_content_set_text(content, final_text, final_len, err);
		}
	}
	for (i = 0; rc == TAU_OK && i < response.tool_call_count; i++) {
		const tau_client_tool_call *call = &response.tool_calls[i];
		tau_ai_content *content;

		if (call->id == NULL || call->name == NULL) {
			tau_err_set(err, TAU_ERR_PROVIDER, "client",
						"custom provider tool calls require id and name");
			rc = TAU_ERR_PROVIDER;
			break;
		}
		content = tau_ai_message_add(&message, TAU_AI_CONTENT_TOOL_CALL, err);
		if (content == NULL) {
			rc = err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
		} else {
			rc = tau_ai_content_set_tool_call(content, call->id, call->name,
											  call->arguments_json != NULL ? call->arguments_json
																		   : "{}",
											  err);
		}
	}
	if (rc == TAU_OK) {
		message.usage.input = response.input_tokens;
		message.usage.output = response.output_tokens;
		message.usage.cache_read = response.cache_read_tokens;
		message.usage.cache_write = response.cache_write_tokens;
		message.usage.cost_total = response.cost_total;
		message.stop_reason = custom_stop_reason(response.stop_reason, response.tool_call_count);
		if (response.error_message != NULL) {
			rc = tau_ai_message_set_error(&message, response.error_message, err);
		}
	}
	if (rc == TAU_OK) {
		memset(&event, 0, sizeof(event));
		event.type = TAU_AI_EVENT_DONE;
		event.message = &message;
		on_event(&event, ctx);
	}
	tau_ai_message_free(&message);
	tau_ai_message_free(&partial);
	tau_str_free(&emit.text);
	return rc;
}

tau_client *tau_client_new(const tau_client_config *config, tau_error *error) {
	tau_client *client;
	tau_ai_model_spec spec;
	const tau_ai_model *model_info = NULL;
	const char *api = NULL;
	const char *base_url = NULL;
	const char *thinking = NULL;
	tau_err err;
	int rc;

	public_error_clear(error);
	if (config == NULL || config->model == NULL || config->model[0] == '\0') {
		public_error_set(error, TAU_STATUS_INVALID, "config.model is required");
		return NULL;
	}
	client = (tau_client *)calloc(1, sizeof(*client));
	if (client == NULL) {
		public_error_set(error, TAU_STATUS_NOMEM, "out of memory creating client");
		return NULL;
	}
	tau_err_clear(&err);
	tau_ai_auth_init(&client->auth);
	tau_ai_faux_init(&client->faux);
	tau_coding_tools_init(&client->tools);
	tau_str_init(&client->provider_id);
	tau_str_init(&client->model_id);
	tau_str_init(&client->base_url);
	tau_str_init(&client->cwd);
	tau_str_init(&client->system_prompt);
	tau_str_init(&client->last_text);
	tau_str_init(&client->message_text);
	client->on_event = config->on_event;
	client->event_ctx = config->event_ctx;

	rc = resolve_client_cwd(config->cwd, &client->cwd, &err);
	if (rc != TAU_OK) {
		goto fail;
	}
	rc = tau_ai_model_parse(config->model, &spec, &err);
	if (rc != TAU_OK) {
		goto fail;
	}
	client->provider_fn = config->provider_fn;
	client->provider_ctx = config->provider_ctx;
	if (client->provider_fn != NULL) {
		api = "custom";
		model_info = NULL;
		client->model_info = NULL;
	} else {
		model_info = tau_ai_catalog_find(spec.provider, spec.id);
		client->model_info = model_info;
		if (strcmp(spec.provider, "faux") == 0) {
			api = "faux";
		} else if (model_info != NULL) {
			api = model_info->api;
		} else if (strcmp(spec.provider, "anthropic") == 0) {
			api = "anthropic-messages";
		} else if (strcmp(spec.provider, "openai") == 0) {
			api = "openai-completions";
		} else if (strcmp(spec.provider, "deepseek") == 0) {
			api = "openai-completions";
		} else {
			tau_err_set(&err, TAU_ERR_INVALID, "client", "unknown provider '%s'",
						spec.provider);
			rc = TAU_ERR_INVALID;
			goto fail;
		}
	}
	rc = tau_str_set(&client->provider_id, spec.provider, strlen(spec.provider), &err);
	if (rc == TAU_OK) {
		rc = tau_str_set(&client->model_id, spec.id, strlen(spec.id), &err);
	}
	if (rc != TAU_OK) {
		goto fail;
	}
	base_url = config->base_url != NULL ? config->base_url
										: (model_info != NULL ? model_info->base_url : NULL);
	if (base_url == NULL && strcmp(spec.provider, "deepseek") == 0) {
		base_url = "https://api.deepseek.com";
	}
	if (base_url != NULL) {
		rc = tau_str_set(&client->base_url, base_url, strlen(base_url), &err);
		if (rc != TAU_OK) {
			goto fail;
		}
	}
	thinking = config->thinking_level != NULL
				   ? config->thinking_level
				   : (spec.has_thinking ? spec.thinking : NULL);

	if (client->provider_fn != NULL) {
		client->custom_provider.api = client->provider_id.data;
		client->custom_provider.state = client;
		client->custom_provider.stream = client_custom_stream;
		client->provider = &client->custom_provider;
	} else if (strcmp(api, "faux") == 0) {
		const char *text = config->faux_text != NULL ? config->faux_text : "faux response";

		rc = tau_ai_faux_set_text(&client->faux, text, strlen(text), &err);
		if (rc != TAU_OK) {
			goto fail;
		}
		client->faux_provider = tau_ai_provider_faux(&client->faux);
		client->provider = &client->faux_provider;
	} else {
		rc = tau_ai_auth_resolve_default(&client->auth, spec.provider, config->api_key, &err);
		if (rc != TAU_OK) {
			goto fail;
		}
		client->provider = tau_ai_provider_find(api);
		if (client->provider == NULL) {
			tau_err_set(&err, TAU_ERR_INVALID, "client", "provider API '%s' is not implemented",
						api);
			rc = TAU_ERR_INVALID;
			goto fail;
		}
	}

	if (config->mcp_config_path != NULL) {
		rc = tau_mcp_manager_load_file(tau_str_cstr(&client->cwd), config->mcp_config_path,
									   NULL, NULL, &client->mcp, &err);
		if (rc != TAU_OK) {
			goto fail;
		}
	}
	{
		size_t mcp_tools = tau_mcp_manager_tool_count(client->mcp);

		if (mcp_tools > (size_t)-1 - 7) {
			tau_err_set(&err, TAU_ERR_NOMEM, "client", "too many tools");
			rc = TAU_ERR_NOMEM;
			goto fail;
		}
		client->tool_capacity = 7 + mcp_tools;
		client->tool_list = (tau_agent_tool *)calloc(client->tool_capacity,
													 sizeof(*client->tool_list));
		if (client->tool_list == NULL) {
			tau_err_set(&err, TAU_ERR_NOMEM, "client", "out of memory creating tools");
			rc = TAU_ERR_NOMEM;
			goto fail;
		}
	}
	rc = tau_coding_tools_set_cwd(&client->tools, tau_str_cstr(&client->cwd), &err);
	if (rc == TAU_OK) {
		rc = tau_coding_tools_make(&client->tools, client->tool_list, client->tool_capacity,
								   &client->tool_count, &err);
	}
	if (rc == TAU_OK && client->mcp != NULL) {
		rc = tau_mcp_manager_append_agent_tools(client->mcp, client->tool_list,
												client->tool_capacity, &client->tool_count, &err);
	}
	if (rc == TAU_OK) {
		rc = tau_coding_tools_select(client->tool_list, &client->tool_count, config->tools,
									 config->exclude_tools, config->no_tools, &err);
	}
	if (rc == TAU_OK) {
		rc = tau_system_prompt_build(config->system_prompt, NULL, NULL, NULL,
									 client->tool_list, client->tool_count,
									 tau_str_cstr(&client->cwd), &client->system_prompt, &err);
	}
	if (rc == TAU_OK) {
		rc = open_session(client, config, &err);
	}
	if (rc != TAU_OK) {
		goto fail;
	}
	{
		tau_agent_config agent_config;

		memset(&agent_config, 0, sizeof(agent_config));
		agent_config.provider = client->provider;
		agent_config.base_url = client->base_url.len != 0 ? client->base_url.data : NULL;
		agent_config.api_key = client->provider == &client->faux_provider
								 ? NULL
								 : (client->provider == &client->custom_provider
										? config->api_key
										: client->auth.api_key);
		agent_config.model = tau_str_cstr(&client->model_id);
		agent_config.system_prompt = tau_str_cstr(&client->system_prompt);
		agent_config.tools = client->tool_list;
		agent_config.tool_len = client->tool_count;
		agent_config.tool_mode = TAU_AGENT_TOOL_PARALLEL;
		agent_config.max_tokens = config->max_tokens != 0
									 ? config->max_tokens
									 : (model_info != NULL ? model_info->max_tokens : 0);
		agent_config.thinking_level = thinking;
		agent_config.timeout_ms = config->timeout_ms;
		agent_config.max_retries = config->max_retries;
		agent_config.max_retry_delay_ms = config->max_retry_delay_ms;
		agent_config.on_event = client_event_cb;
		agent_config.event_ctx = client;
		client->agent = tau_agent_new(&agent_config, &err);
		if (client->agent == NULL) {
			rc = err.code != TAU_OK ? err.code : TAU_ERR_NOMEM;
			goto fail;
		}
	}
	{
		tau_ai_message *history = NULL;
		size_t history_len = 0;

		rc = tau_session_active_messages(client->session, &history, &history_len, &err);
		if (rc == TAU_OK && history_len != 0) {
			rc = tau_agent_append_messages(client->agent, history, history_len, &err);
		}
		tau_session_active_messages_free(history, history_len);
		if (rc != TAU_OK) {
			goto fail;
		}
	}
	return client;

fail:
	client->error = err;
	public_error_from_internal(error, &err, "failed to create client");
	tau_client_free(client);
	return NULL;
}

static tau_status client_prompt_common(tau_client *client, const char *text,
									   const tau_client_image *images, size_t image_count,
									   tau_error *error) {
	tau_ai_message message;
	tau_err err;
	int rc;

	public_error_clear(error);
	if (client == NULL || (text == NULL && image_count == 0)) {
		public_error_set(error, TAU_STATUS_INVALID, "client and text or images are required");
		return TAU_STATUS_INVALID;
	}
	if (image_count != 0 && images == NULL) {
		public_error_set(error, TAU_STATUS_INVALID, "images must not be NULL");
		return TAU_STATUS_INVALID;
	}
	if (client->prompting) {
		public_error_set(error, TAU_STATUS_STATE, "a prompt is already running");
		return TAU_STATUS_STATE;
	}
	memset(&message, 0, sizeof(message));
	tau_err_clear(&err);
	rc = client_build_message(client, text, images, image_count, &message, &err);
	if (rc != TAU_OK) {
		client->error = err;
		public_error_from_internal(error, &err, "invalid prompt input");
		return status_from_code((tau_err_code)rc);
	}
	client->prompting = true;
	client->failed = false;
	tau_err_clear(&client->error);
	tau_str_clear(&client->last_text);
	tau_err_clear(&err);
	rc = tau_agent_prompt_message(client->agent, &message, &err);
	tau_ai_message_free(&message);
	if (rc == TAU_OK && client->failed) {
		rc = client->error.code != TAU_OK ? client->error.code : TAU_ERR_STATE;
		if (client->error.message[0] == '\0') {
			tau_err_set(&client->error, rc, "client", "agent event handling failed");
		}
		err = client->error;
	}
	if (rc == TAU_OK) {
		size_t count = tau_agent_message_count(client->agent);
		const tau_ai_message *messages = tau_agent_messages(client->agent);

		if (count == 0 || messages == NULL || messages[count - 1].role != TAU_AI_ROLE_ASSISTANT) {
			tau_err_set(&err, TAU_ERR_STATE, "client",
						"prompt did not produce an assistant message");
			rc = TAU_ERR_STATE;
		} else {
			const tau_ai_message *last = &messages[count - 1];

			if (last->stop_reason == TAU_AI_STOP_ERROR ||
				last->stop_reason == TAU_AI_STOP_ABORTED ||
				last->stop_reason == TAU_AI_STOP_PENDING) {
				tau_err_set(&err,
							last->stop_reason == TAU_AI_STOP_ABORTED ? TAU_ERR_CANCELED
																	: TAU_ERR_PROVIDER,
							"client", "%s", last->error_message != NULL
												 ? last->error_message
												 : "assistant response failed");
				rc = err.code;
			} else {
				rc = extract_text(last, &client->last_text, &err);
			}
		}
	}
	client->prompting = false;
	if (rc != TAU_OK) {
		client->error = err;
		public_error_from_internal(error, &err, "prompt failed");
		return status_from_code((tau_err_code)rc);
	}
	return TAU_STATUS_OK;
}

tau_status tau_client_prompt(tau_client *client, const char *text, tau_error *error) {
	return client_prompt_common(client, text, NULL, 0, error);
}

tau_status tau_client_prompt_images(tau_client *client, const char *text,
									const tau_client_image *images, size_t image_count,
									tau_error *error) {
	return client_prompt_common(client, text, images, image_count, error);
}

void tau_client_abort(tau_client *client) {
	if (client != NULL) {
		tau_agent_abort(client->agent);
	}
}

tau_status tau_client_steer(tau_client *client, const char *text, tau_error *error) {
	return client_queue_common(client, text, NULL, 0, false, error);
}

tau_status tau_client_follow_up(tau_client *client, const char *text, tau_error *error) {
	return client_queue_common(client, text, NULL, 0, true, error);
}

tau_status tau_client_steer_images(tau_client *client, const char *text,
								   const tau_client_image *images, size_t image_count,
								   tau_error *error) {
	return client_queue_common(client, text, images, image_count, false, error);
}

tau_status tau_client_follow_up_images(tau_client *client, const char *text,
									   const tau_client_image *images, size_t image_count,
									   tau_error *error) {
	return client_queue_common(client, text, images, image_count, true, error);
}

void tau_client_clear_queues(tau_client *client) {
	if (client != NULL) {
		tau_agent_clear_queues(client->agent);
	}
}

const char *tau_client_last_text(const tau_client *client) {
	if (client == NULL || client->last_text.data == NULL) {
		return "";
	}
	return client->last_text.data;
}

size_t tau_client_message_count(const tau_client *client) {
	return client != NULL ? tau_agent_message_count(client->agent) : 0;
}

static size_t client_message_image_count(const tau_ai_message *message) {
	size_t count = 0;
	size_t i;

	for (i = 0; message != NULL && i < message->content_len; i++) {
		const tau_ai_content *content = &message->content[i];
		size_t j;

		if (content->type == TAU_AI_CONTENT_IMAGE) {
			count++;
		}
		if (content->type == TAU_AI_CONTENT_TOOL_RESULT) {
			for (j = 0; j < content->part_len; j++) {
				if (content->parts[j].type == TAU_AI_CONTENT_IMAGE) {
					count++;
				}
			}
		}
	}
	return count;
}

static const tau_ai_content *client_message_image_at(const tau_ai_message *message,
													 size_t image_index) {
	size_t seen = 0;
	size_t i;

	for (i = 0; message != NULL && i < message->content_len; i++) {
		const tau_ai_content *content = &message->content[i];
		size_t j;

		if (content->type == TAU_AI_CONTENT_IMAGE) {
			if (seen == image_index) {
				return content;
			}
			seen++;
		}
		if (content->type == TAU_AI_CONTENT_TOOL_RESULT) {
			for (j = 0; j < content->part_len; j++) {
				if (content->parts[j].type == TAU_AI_CONTENT_IMAGE) {
					if (seen == image_index) {
						return &content->parts[j];
					}
					seen++;
				}
			}
		}
	}
	return NULL;
}

tau_status tau_client_message_at(tau_client *client, size_t index, tau_client_message *out,
								 tau_error *error) {
	const tau_ai_message *messages;
	size_t count;
	size_t i;
	tau_err err;
	int rc = TAU_OK;

	public_error_clear(error);
	if (client == NULL || out == NULL) {
		public_error_set(error, TAU_STATUS_INVALID, "client and out are required");
		return TAU_STATUS_INVALID;
	}
	count = tau_agent_message_count(client->agent);
	messages = tau_agent_messages(client->agent);
	if (index >= count || messages == NULL) {
		public_error_set(error, TAU_STATUS_INVALID, "message index out of range");
		return TAU_STATUS_INVALID;
	}
	tau_str_clear(&client->message_text);
	tau_err_clear(&err);
	for (i = 0; rc == TAU_OK && i < messages[index].content_len; i++) {
		const tau_ai_content *content = &messages[index].content[i];

		if ((content->type == TAU_AI_CONTENT_TEXT ||
			 content->type == TAU_AI_CONTENT_TOOL_RESULT) &&
			content->text != NULL) {
			rc = tau_str_append(&client->message_text, content->text, content->text_len, &err);
		}
	}
	if (rc != TAU_OK) {
		client->error = err;
		public_error_from_internal(error, &err, "failed to read message text");
		return status_from_code((tau_err_code)rc);
	}
	out->role = client_role(messages[index].role);
	out->timestamp_ms = messages[index].timestamp_ms;
	out->content_count = messages[index].content_len;
	out->image_count = client_message_image_count(&messages[index]);
	out->text = client->message_text.data != NULL ? client->message_text.data : "";
	out->text_len = client->message_text.len;
	return TAU_STATUS_OK;
}

tau_status tau_client_message_image_at(tau_client *client, size_t index, size_t image_index,
									  tau_client_image_view *out, tau_error *error) {
	const tau_ai_message *messages;
	const tau_ai_content *image;
	size_t count;

	public_error_clear(error);
	if (client == NULL || out == NULL) {
		public_error_set(error, TAU_STATUS_INVALID, "client and out are required");
		return TAU_STATUS_INVALID;
	}
	count = tau_agent_message_count(client->agent);
	messages = tau_agent_messages(client->agent);
	if (index >= count || messages == NULL) {
		public_error_set(error, TAU_STATUS_INVALID, "message index out of range");
		return TAU_STATUS_INVALID;
	}
	image = client_message_image_at(&messages[index], image_index);
	if (image == NULL) {
		public_error_set(error, TAU_STATUS_INVALID, "image index out of range");
		return TAU_STATUS_INVALID;
	}
	out->mime_type = image->mime_type != NULL ? image->mime_type : "";
	out->data = image->data;
	out->data_len = image->data_len;
	return TAU_STATUS_OK;
}

const char *tau_client_session_id(const tau_client *client) {
	return client != NULL && client->session != NULL ? tau_session_id(client->session) : NULL;
}

const char *tau_client_session_path(const tau_client *client) {
	return client != NULL && client->session != NULL ? tau_session_path(client->session) : NULL;
}
