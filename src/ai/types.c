#include "ai/types.h"

#include <stdlib.h>
#include <string.h>

static char *dup_n(const char *data, size_t len, tau_err *err) {
	char *copy;

	if (data == NULL && len != 0) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-types", "null string");
		return NULL;
	}
	if (len == (size_t)-1) {
		tau_err_set(err, TAU_ERR_NOMEM, "ai-types", "string is too large");
		return NULL;
	}
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "ai-types", "out of memory copying string");
		return NULL;
	}
	if (len != 0) {
		memcpy(copy, data, len);
	}
	copy[len] = '\0';
	return copy;
}

static char *dup_cstr(const char *data, tau_err *err) {
	if (data == NULL) {
		return NULL;
	}
	return dup_n(data, strlen(data), err);
}

void tau_ai_content_init(tau_ai_content *content, tau_ai_content_type type) {
	if (content == NULL) {
		return;
	}
	memset(content, 0, sizeof(*content));
	content->type = type;
}

void tau_ai_content_free(tau_ai_content *content) {
	size_t i;

	if (content == NULL) {
		return;
	}
	for (i = 0; i < content->part_len; i++) {
		tau_ai_content_free(&content->parts[i]);
	}
	free(content->parts);
	free(content->text);
	free(content->signature);
	free(content->mime_type);
	free(content->data);
	free(content->tool_call_id);
	free(content->tool_name);
	free(content->arguments_json);
	memset(content, 0, sizeof(*content));
}

tau_ai_content *tau_ai_content_add_part(tau_ai_content *content, tau_ai_content_type type,
										tau_err *err) {
	tau_ai_content *next;
	size_t cap;

	if (content == NULL || (type != TAU_AI_CONTENT_TEXT && type != TAU_AI_CONTENT_IMAGE)) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-types", "invalid tool result part");
		return NULL;
	}
	if (content->part_len == content->part_cap) {
		cap = content->part_cap == 0 ? 4 : content->part_cap * 2;
		if (cap < content->part_cap || cap > ((size_t)-1) / sizeof(*next)) {
			tau_err_set(err, TAU_ERR_NOMEM, "ai-types", "tool result parts are too large");
			return NULL;
		}
		next = (tau_ai_content *)realloc(content->parts, cap * sizeof(*next));
		if (next == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "ai-types", "out of memory growing tool result parts");
			return NULL;
		}
		content->parts = next;
		content->part_cap = cap;
	}
	memset(&content->parts[content->part_len], 0, sizeof(content->parts[content->part_len]));
	content->parts[content->part_len].type = type;
	return &content->parts[content->part_len++];
}

int tau_ai_content_set_text(tau_ai_content *content, const char *text, size_t len, tau_err *err) {
	char *copy;

	if (content == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-types", "null content");
		return TAU_ERR_INVALID;
	}
	copy = dup_n(text, len, err);
	if (copy == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	tau_ai_content_free(content);
	content->type = TAU_AI_CONTENT_TEXT;
	content->text = copy;
	content->text_len = len;
	return TAU_OK;
}

int tau_ai_content_set_thinking(tau_ai_content *content, const char *text, size_t len,
								const char *signature, tau_err *err) {
	char *text_copy;
	char *signature_copy = NULL;

	if (content == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-types", "null content");
		return TAU_ERR_INVALID;
	}
	text_copy = dup_n(text, len, err);
	if (text_copy == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (signature != NULL) {
		signature_copy = dup_cstr(signature, err);
		if (signature_copy == NULL) {
			free(text_copy);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	tau_ai_content_free(content);
	content->type = TAU_AI_CONTENT_THINKING;
	content->text = text_copy;
	content->text_len = len;
	content->signature = signature_copy;
	return TAU_OK;
}

int tau_ai_content_set_image(tau_ai_content *content, const char *mime_type,
							 const void *data, size_t len, tau_err *err) {
	char *mime_copy;
	unsigned char *data_copy = NULL;

	if (content == NULL || mime_type == NULL || (data == NULL && len != 0)) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-types", "invalid image content");
		return TAU_ERR_INVALID;
	}
	mime_copy = dup_cstr(mime_type, err);
	if (mime_copy == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (len != 0) {
		data_copy = (unsigned char *)malloc(len);
		if (data_copy == NULL) {
			free(mime_copy);
			tau_err_set(err, TAU_ERR_NOMEM, "ai-types", "out of memory copying image");
			return TAU_ERR_NOMEM;
		}
		memcpy(data_copy, data, len);
	}
	tau_ai_content_free(content);
	content->type = TAU_AI_CONTENT_IMAGE;
	content->mime_type = mime_copy;
	content->data = data_copy;
	content->data_len = len;
	return TAU_OK;
}

int tau_ai_content_set_tool_call(tau_ai_content *content, const char *id, const char *name,
								 const char *arguments_json, tau_err *err) {
	char *id_copy;
	char *name_copy;
	char *args_copy;

	if (content == NULL || id == NULL || name == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-types", "invalid tool call");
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
	tau_ai_content_free(content);
	content->type = TAU_AI_CONTENT_TOOL_CALL;
	content->tool_call_id = id_copy;
	content->tool_name = name_copy;
	content->arguments_json = args_copy;
	return TAU_OK;
}

int tau_ai_content_set_tool_result(tau_ai_content *content, const char *call_id,
								   const char *name, const char *text, size_t len,
								   bool is_error, tau_err *err) {
	char *id_copy;
	char *name_copy;
	char *text_copy;

	if (content == NULL || call_id == NULL || name == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-types", "invalid tool result");
		return TAU_ERR_INVALID;
	}
	id_copy = dup_cstr(call_id, err);
	name_copy = dup_cstr(name, err);
	text_copy = dup_n(text, len, err);
	if (id_copy == NULL || name_copy == NULL || text_copy == NULL) {
		free(id_copy);
		free(name_copy);
		free(text_copy);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	tau_ai_content_free(content);
	content->type = TAU_AI_CONTENT_TOOL_RESULT;
	content->tool_call_id = id_copy;
	content->tool_name = name_copy;
	content->text = text_copy;
	content->text_len = len;
	content->is_error = is_error;
	return TAU_OK;
}

void tau_ai_message_init(tau_ai_message *message, tau_ai_role role, int64_t timestamp_ms) {
	if (message == NULL) {
		return;
	}
	memset(message, 0, sizeof(*message));
	message->role = role;
	message->stop_reason = TAU_AI_STOP_PENDING;
	message->timestamp_ms = timestamp_ms;
}

void tau_ai_message_free(tau_ai_message *message) {
	size_t i;

	if (message == NULL) {
		return;
	}
	for (i = 0; i < message->content_len; i++) {
		tau_ai_content_free(&message->content[i]);
	}
	free(message->content);
	free(message->provider);
	free(message->model);
	free(message->response_id);
	free(message->error_message);
	memset(message, 0, sizeof(*message));
}

tau_ai_content *tau_ai_message_add(tau_ai_message *message, tau_ai_content_type type, tau_err *err) {
	tau_ai_content *next;
	size_t cap;

	if (message == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-types", "null message");
		return NULL;
	}
	if (message->content_len == message->content_cap) {
		if (message->content_cap > ((size_t)-1) / 2) {
			tau_err_set(err, TAU_ERR_NOMEM, "ai-types", "content array overflow");
			return NULL;
		}
		cap = message->content_cap != 0 ? message->content_cap * 2 : 4;
		if (cap > ((size_t)-1) / sizeof(*next)) {
			tau_err_set(err, TAU_ERR_NOMEM, "ai-types", "content array overflow");
			return NULL;
		}
		next = (tau_ai_content *)realloc(message->content, cap * sizeof(*next));
		if (next == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "ai-types", "out of memory growing message");
			return NULL;
		}
		message->content = next;
		message->content_cap = cap;
	}
	tau_ai_content_init(&message->content[message->content_len], type);
	return &message->content[message->content_len++];
}

int tau_ai_message_set_meta(tau_ai_message *message, const char *provider, const char *model,
							tau_err *err) {
	char *provider_copy = NULL;
	char *model_copy = NULL;

	if (message == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-types", "null message");
		return TAU_ERR_INVALID;
	}
	if (provider != NULL) {
		provider_copy = dup_cstr(provider, err);
		if (provider_copy == NULL) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	if (model != NULL) {
		model_copy = dup_cstr(model, err);
		if (model_copy == NULL) {
			free(provider_copy);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	free(message->provider);
	free(message->model);
	message->provider = provider_copy;
	message->model = model_copy;
	return TAU_OK;
}

static int replace_field(char **field, const char *value, tau_err *err) {
	char *copy = NULL;

	if (value != NULL) {
		copy = dup_cstr(value, err);
		if (copy == NULL) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	free(*field);
	*field = copy;
	return TAU_OK;
}

int tau_ai_message_set_response_id(tau_ai_message *message, const char *response_id, tau_err *err) {
	if (message == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-types", "null message");
		return TAU_ERR_INVALID;
	}
	return replace_field(&message->response_id, response_id, err);
}

int tau_ai_message_set_error(tau_ai_message *message, const char *text, tau_err *err) {
	int rc;

	if (message == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-types", "null message");
		return TAU_ERR_INVALID;
	}
	rc = replace_field(&message->error_message, text, err);
	if (rc == TAU_OK) {
		message->stop_reason = text != NULL ? TAU_AI_STOP_ERROR : TAU_AI_STOP_PENDING;
	}
	return rc;
}

int tau_ai_message_copy(tau_ai_message *dst, const tau_ai_message *src, tau_err *err) {
	size_t i;
	size_t j;
	int rc;

	if (dst == NULL || src == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-types", "null message");
		return TAU_ERR_INVALID;
	}
	tau_ai_message_init(dst, src->role, src->timestamp_ms);
	dst->usage = src->usage;
	dst->stop_reason = src->stop_reason;
	rc = tau_ai_message_set_meta(dst, src->provider, src->model, err);
	if (rc != TAU_OK) {
		goto fail;
	}
	rc = tau_ai_message_set_response_id(dst, src->response_id, err);
	if (rc != TAU_OK) {
		goto fail;
	}
	if (src->error_message != NULL) {
		rc = tau_ai_message_set_error(dst, src->error_message, err);
		if (rc != TAU_OK) {
			goto fail;
		}
	}
	for (i = 0; i < src->content_len; i++) {
		const tau_ai_content *content = &src->content[i];
		tau_ai_content *copy = tau_ai_message_add(dst, content->type, err);
		if (copy == NULL) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			goto fail;
		}
		switch (content->type) {
		case TAU_AI_CONTENT_TEXT:
			rc = tau_ai_content_set_text(copy, content->text != NULL ? content->text : "",
										 content->text_len, err);
			break;
		case TAU_AI_CONTENT_THINKING:
			rc = tau_ai_content_set_thinking(copy, content->text != NULL ? content->text : "",
											content->text_len, content->signature, err);
			break;
		case TAU_AI_CONTENT_IMAGE:
			rc = tau_ai_content_set_image(copy, content->mime_type, content->data,
										 content->data_len, err);
			break;
		case TAU_AI_CONTENT_TOOL_CALL:
			rc = tau_ai_content_set_tool_call(copy, content->tool_call_id, content->tool_name,
											 content->arguments_json, err);
			break;
		case TAU_AI_CONTENT_TOOL_RESULT:
			rc = tau_ai_content_set_tool_result(copy, content->tool_call_id, content->tool_name,
											   content->text != NULL ? content->text : "",
											   content->text_len, content->is_error, err);
			for (j = 0; rc == TAU_OK && j < content->part_len; j++) {
				const tau_ai_content *part = &content->parts[j];
				tau_ai_content *part_copy =
					tau_ai_content_add_part(copy, part->type, err);

				if (part_copy == NULL) {
					rc = err != NULL ? err->code : TAU_ERR_NOMEM;
				} else if (part->type == TAU_AI_CONTENT_TEXT) {
					rc = tau_ai_content_set_text(part_copy, part->text != NULL ? part->text : "",
												 part->text_len, err);
				} else if (part->type == TAU_AI_CONTENT_IMAGE) {
					rc = tau_ai_content_set_image(part_copy, part->mime_type, part->data,
												  part->data_len, err);
				}
			}
			break;
		default:
			rc = TAU_ERR_INVALID;
			tau_err_set(err, rc, "ai-types", "unknown content type");
			break;
		}
		if (rc != TAU_OK) {
			goto fail;
		}
	}
	return TAU_OK;

fail:
	tau_ai_message_free(dst);
	return rc;
}

const char *tau_ai_role_name(tau_ai_role role) {
	switch (role) {
	case TAU_AI_ROLE_SYSTEM:
		return "system";
	case TAU_AI_ROLE_USER:
		return "user";
	case TAU_AI_ROLE_ASSISTANT:
		return "assistant";
	case TAU_AI_ROLE_TOOL_RESULT:
		return "toolResult";
	}
	return "unknown";
}

const char *tau_ai_stop_reason_name(tau_ai_stop_reason reason) {
	switch (reason) {
	case TAU_AI_STOP_PENDING:
		return "pending";
	case TAU_AI_STOP_STOP:
		return "stop";
	case TAU_AI_STOP_LENGTH:
		return "length";
	case TAU_AI_STOP_TOOL_USE:
		return "toolUse";
	case TAU_AI_STOP_ERROR:
		return "error";
	case TAU_AI_STOP_ABORTED:
		return "aborted";
	}
	return "unknown";
}

const char *tau_ai_event_type_name(tau_ai_event_type type) {
	switch (type) {
	case TAU_AI_EVENT_START:
		return "start";
	case TAU_AI_EVENT_TEXT_START:
		return "text_start";
	case TAU_AI_EVENT_TEXT_DELTA:
		return "text_delta";
	case TAU_AI_EVENT_TEXT_END:
		return "text_end";
	case TAU_AI_EVENT_THINKING_START:
		return "thinking_start";
	case TAU_AI_EVENT_THINKING_DELTA:
		return "thinking_delta";
	case TAU_AI_EVENT_THINKING_END:
		return "thinking_end";
	case TAU_AI_EVENT_TOOLCALL_START:
		return "toolcall_start";
	case TAU_AI_EVENT_TOOLCALL_DELTA:
		return "toolcall_delta";
	case TAU_AI_EVENT_TOOLCALL_END:
		return "toolcall_end";
	case TAU_AI_EVENT_DONE:
		return "done";
	case TAU_AI_EVENT_ERROR:
		return "error";
	}
	return "unknown";
}

const char *tau_ai_content_type_name(tau_ai_content_type type) {
	switch (type) {
	case TAU_AI_CONTENT_TEXT:
		return "text";
	case TAU_AI_CONTENT_THINKING:
		return "thinking";
	case TAU_AI_CONTENT_IMAGE:
		return "image";
	case TAU_AI_CONTENT_TOOL_CALL:
		return "toolCall";
	case TAU_AI_CONTENT_TOOL_RESULT:
		return "toolResult";
	}
	return "unknown";
}
