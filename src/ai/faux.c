#include "ai/faux.h"

#include <stdlib.h>
#include <string.h>

#include "platform/time.h"

static char *dup_n(const char *data, size_t len, tau_err *err) {
	char *copy;

	if (data == NULL && len != 0) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-faux", "null string");
		return NULL;
	}
	if (len == (size_t)-1) {
		tau_err_set(err, TAU_ERR_NOMEM, "ai-faux", "string is too large");
		return NULL;
	}
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "ai-faux", "out of memory");
		return NULL;
	}
	if (len != 0) {
		memcpy(copy, data, len);
	}
	copy[len] = '\0';
	return copy;
}

static char *dup_cstr(const char *text, tau_err *err) {
	if (text == NULL) {
		return NULL;
	}
	return dup_n(text, strlen(text), err);
}

void tau_ai_faux_init(tau_ai_faux *faux) {
	if (faux == NULL) {
		return;
	}
	memset(faux, 0, sizeof(*faux));
	faux->chunk_size = 16;
}

void tau_ai_faux_free(tau_ai_faux *faux) {
	if (faux == NULL) {
		return;
	}
	free(faux->text);
	free(faux->error);
	free(faux->tool_id);
	free(faux->tool_name);
	free(faux->tool_arguments);
	memset(faux, 0, sizeof(*faux));
}

static int replace_string(char **slot, const char *text, size_t len, tau_err *err) {
	char *copy = dup_n(text, len, err);

	if (copy == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	free(*slot);
	*slot = copy;
	return TAU_OK;
}

int tau_ai_faux_set_text(tau_ai_faux *faux, const char *text, size_t len, tau_err *err) {
	if (faux == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-faux", "null faux provider");
		return TAU_ERR_INVALID;
	}
	return replace_string(&faux->text, text, len, err);
}

int tau_ai_faux_set_error(tau_ai_faux *faux, const char *message, tau_err *err) {
	if (faux == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-faux", "null faux provider");
		return TAU_ERR_INVALID;
	}
	if (message == NULL) {
		free(faux->error);
		faux->error = NULL;
		return TAU_OK;
	}
	return replace_string(&faux->error, message, strlen(message), err);
}

int tau_ai_faux_set_tool_call(tau_ai_faux *faux, const char *id, const char *name,
							  const char *arguments_json, tau_err *err) {
	char *id_copy;
	char *name_copy;
	char *args_copy;

	if (faux == NULL || id == NULL || name == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-faux", "invalid tool call");
		return TAU_ERR_INVALID;
	}
	id_copy = dup_cstr(id, err);
	name_copy = dup_cstr(name, err);
	args_copy = dup_cstr(arguments_json != NULL ? arguments_json : "{}", err);
	if (id_copy == NULL || name_copy == NULL || args_copy == NULL) {
		free(id_copy);
		free(name_copy);
		free(args_copy);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	free(faux->tool_id);
	free(faux->tool_name);
	free(faux->tool_arguments);
	faux->tool_id = id_copy;
	faux->tool_name = name_copy;
	faux->tool_arguments = args_copy;
	return TAU_OK;
}

static void emit_text(tau_ai_message *message, size_t index, size_t chunk_size,
					  tau_ai_event_cb cb, void *ctx) {
	tau_ai_content *content = &message->content[index];
	tau_ai_event event;
	size_t offset = 0;
	size_t chunk;

	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_TEXT_START;
	event.content_index = index;
	event.partial = message;
	event.text = content->text;
	event.text_len = content->text_len;
	cb(&event, ctx);

	if (chunk_size == 0) {
		chunk_size = 16;
	}
	while (offset < content->text_len) {
		chunk = content->text_len - offset;
		if (chunk > chunk_size) {
			chunk = chunk_size;
		}
		memset(&event, 0, sizeof(event));
		event.type = TAU_AI_EVENT_TEXT_DELTA;
		event.content_index = index;
		event.partial = message;
		event.delta = content->text + offset;
		event.delta_len = chunk;
		cb(&event, ctx);
		offset += chunk;
	}

	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_TEXT_END;
	event.content_index = index;
	event.partial = message;
	event.text = content->text;
	event.text_len = content->text_len;
	cb(&event, ctx);
}

static void emit_tool_call(tau_ai_message *message, size_t index, size_t chunk_size,
						   tau_ai_event_cb cb, void *ctx) {
	tau_ai_content *content = &message->content[index];
	tau_ai_event event;
	size_t args_len = content->arguments_json != NULL ? strlen(content->arguments_json) : 0;
	size_t offset = 0;
	size_t chunk;

	if (chunk_size == 0) {
		chunk_size = args_len != 0 ? args_len : 1;
	}
	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_TOOLCALL_START;
	event.content_index = index;
	event.partial = message;
	event.tool_call = content;
	cb(&event, ctx);

	while (offset < args_len) {
		chunk = args_len - offset;
		if (chunk > chunk_size) {
			chunk = chunk_size;
		}
		memset(&event, 0, sizeof(event));
		event.type = TAU_AI_EVENT_TOOLCALL_DELTA;
		event.content_index = index;
		event.partial = message;
		event.tool_call = content;
		event.delta = content->arguments_json + offset;
		event.delta_len = chunk;
		cb(&event, ctx);
		offset += chunk;
	}

	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_TOOLCALL_END;
	event.content_index = index;
	event.partial = message;
	event.tool_call = content;
	cb(&event, ctx);
}

int tau_ai_faux_stream(tau_ai_faux *faux, const tau_ai_request *request, tau_ai_event_cb cb,
					   void *ctx, tau_err *err) {
	tau_ai_message message;
	tau_ai_event event;
	tau_ai_content *content;
	tau_err provider_error;
	tau_ai_stop_reason reason = TAU_AI_STOP_STOP;
	size_t text_index;
	size_t tool_index;
	const char *model;

	if (faux == NULL || cb == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-faux", "null faux provider or callback");
		return TAU_ERR_INVALID;
	}
	model = request != NULL && request->model != NULL ? request->model : "faux";
	tau_ai_message_init(&message, TAU_AI_ROLE_ASSISTANT, (int64_t)tau_wall_ms());
	if (tau_ai_message_set_meta(&message, "faux", model, err) != TAU_OK) {
		tau_ai_message_free(&message);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}

	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_START;
	event.partial = &message;
	cb(&event, ctx);

	if (faux->error != NULL) {
		tau_err_set(&provider_error, TAU_ERR_PROVIDER, "ai-faux", "%s", faux->error);
		message.error_message = dup_cstr(faux->error, err);
		if (message.error_message == NULL) {
			tau_ai_message_free(&message);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		message.stop_reason = TAU_AI_STOP_ERROR;
		memset(&event, 0, sizeof(event));
		event.type = TAU_AI_EVENT_ERROR;
		event.partial = &message;
		event.message = &message;
		event.reason = TAU_AI_STOP_ERROR;
		event.error = &provider_error;
		cb(&event, ctx);
		tau_ai_message_free(&message);
		return TAU_OK;
	}

	text_index = (size_t)-1;
	tool_index = (size_t)-1;
	if (faux->text != NULL) {
		text_index = message.content_len;
		content = tau_ai_message_add(&message, TAU_AI_CONTENT_TEXT, err);
		if (content == NULL) {
			tau_ai_message_free(&message);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		if (tau_ai_content_set_text(content, faux->text, strlen(faux->text), err) != TAU_OK) {
			tau_ai_message_free(&message);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	if (faux->tool_name != NULL) {
		tool_index = message.content_len;
		content = tau_ai_message_add(&message, TAU_AI_CONTENT_TOOL_CALL, err);
		if (content == NULL) {
			tau_ai_message_free(&message);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		if (tau_ai_content_set_tool_call(content, faux->tool_id != NULL ? faux->tool_id : "call-faux",
										  faux->tool_name,
										  faux->tool_arguments != NULL ? faux->tool_arguments : "{}",
										  err) != TAU_OK) {
			tau_ai_message_free(&message);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		reason = TAU_AI_STOP_TOOL_USE;
	}

	if (text_index != (size_t)-1) {
		emit_text(&message, text_index, faux->chunk_size, cb, ctx);
	}
	if (tool_index != (size_t)-1) {
		emit_tool_call(&message, tool_index, faux->chunk_size, cb, ctx);
	}
	message.stop_reason = reason;
	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_DONE;
	event.message = &message;
	event.reason = reason;
	cb(&event, ctx);
	tau_ai_message_free(&message);
	return TAU_OK;
}
