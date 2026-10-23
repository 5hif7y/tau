#include "ai/anthropic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/base64.h"
#include "core/http.h"
#include "core/sched.h"
#include "core/sse.h"
#include "core/str.h"
#include "platform/time.h"
#include "yyjson.h"

#define ANTHROPIC_DEFAULT_BASE_URL "https://api.anthropic.com"
#define ANTHROPIC_DEFAULT_MAX_TOKENS 1024u
#define ANTHROPIC_DEFAULT_TIMEOUT_MS 120000u
#define ANTHROPIC_MAX_BLOCK_INDEX 4096u

typedef struct {
	tau_sched sched;
	tau_http_client http;
	tau_http_handle *handle;
	tau_sse sse;
	tau_ai_message message;
	tau_str raw_body;
	tau_ai_event_cb cb;
	void *userdata;
	tau_err_code result;
	bool sched_ready;
	bool finished;
	bool started;
} anthropic_stream;

static yyjson_doc *read_json(const char *data, size_t len) {
	union {
		const char *readonly;
		char *writable;
	} cast;

	cast.readonly = data;
	return yyjson_read_opts(cast.writable, len, YYJSON_READ_NOFLAG, NULL, NULL);
}

static yyjson_val *obj_get(yyjson_val *obj, const char *key) {
	if (obj == NULL || !yyjson_is_obj(obj)) {
		return NULL;
	}
	return yyjson_obj_get(obj, key);
}

static const char *val_str(yyjson_val *obj, const char *key) {
	yyjson_val *value = obj_get(obj, key);

	if (value == NULL || !yyjson_is_str(value)) {
		return NULL;
	}
	return yyjson_get_str(value);
}

static bool val_u64(yyjson_val *obj, const char *key, uint64_t *out) {
	yyjson_val *value = obj_get(obj, key);

	if (value == NULL || !yyjson_is_int(value) || yyjson_get_sint(value) < 0) {
		return false;
	}
	*out = (uint64_t)yyjson_get_sint(value);
	return true;
}

static bool append_bytes(char **slot, size_t *len, const char *data, size_t add, tau_err *err) {
	char *next;
	size_t total;

	if (add == 0) {
		return true;
	}
	if (*len > ((size_t)-1) - add - 1) {
		tau_err_set(err, TAU_ERR_NOMEM, "anthropic", "content is too large");
		return false;
	}
	total = *len + add;
	next = (char *)realloc(*slot, total + 1);
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "anthropic", "out of memory growing content");
		return false;
	}
	memcpy(next + *len, data, add);
	next[total] = '\0';
	*slot = next;
	*len = total;
	return true;
}

static char *copy_string(const char *text) {
	size_t len;
	char *copy;

	if (text == NULL) {
		return NULL;
	}
	len = strlen(text);
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		return NULL;
	}
	memcpy(copy, text, len + 1);
	return copy;
}

static void emit_simple(anthropic_stream *stream, tau_ai_event_type type, size_t index,
						const char *delta, size_t delta_len, const tau_ai_content *tool_call) {
	tau_ai_event event;

	memset(&event, 0, sizeof(event));
	event.type = type;
	event.content_index = index;
	event.partial = &stream->message;
	event.delta = delta;
	event.delta_len = delta_len;
	event.text = delta;
	event.text_len = delta_len;
	event.tool_call = tool_call;
	stream->cb(&event, stream->userdata);
}

static void emit_done(anthropic_stream *stream) {
	tau_ai_event event;

	if (stream->finished) {
		return;
	}
	if (stream->message.stop_reason == TAU_AI_STOP_PENDING) {
		stream->message.stop_reason = TAU_AI_STOP_STOP;
	}
	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_DONE;
	event.message = &stream->message;
	event.partial = &stream->message;
	event.reason = stream->message.stop_reason;
	stream->cb(&event, stream->userdata);
	stream->finished = true;
	stream->result = TAU_OK;
	if (stream->sched_ready) {
		tau_sched_stop(&stream->sched);
	}
}

static void emit_error(anthropic_stream *stream, tau_err_code code, const char *message) {
	tau_err error;
	tau_ai_event event;

	if (stream->finished) {
		return;
	}
	(void)tau_ai_message_set_error(&stream->message, message, NULL);
	stream->message.stop_reason = TAU_AI_STOP_ERROR;
	tau_err_set(&error, code, "anthropic", "%s", message != NULL ? message : "provider error");
	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_ERROR;
	event.message = &stream->message;
	event.partial = &stream->message;
	event.reason = TAU_AI_STOP_ERROR;
	event.error = &error;
	stream->cb(&event, stream->userdata);
	stream->finished = true;
	stream->result = code;
	if (stream->sched_ready) {
		tau_sched_stop(&stream->sched);
	}
}

static void ensure_started(anthropic_stream *stream) {
	tau_ai_event event;

	if (stream->started) {
		return;
	}
	stream->started = true;
	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_START;
	event.partial = &stream->message;
	stream->cb(&event, stream->userdata);
}

static tau_ai_content *ensure_content(anthropic_stream *stream, size_t index,
									  tau_ai_content_type type, tau_err *err) {
	while (stream->message.content_len <= index) {
		if (tau_ai_message_add(&stream->message, TAU_AI_CONTENT_TEXT, err) == NULL) {
			return NULL;
		}
	}
	if (stream->message.content[index].type != type) {
		tau_ai_content_free(&stream->message.content[index]);
		tau_ai_content_init(&stream->message.content[index], type);
	}
	return &stream->message.content[index];
}

static tau_ai_stop_reason map_stop_reason(const char *reason) {
	if (reason == NULL) {
		return TAU_AI_STOP_PENDING;
	}
	if (strcmp(reason, "max_tokens") == 0 || strcmp(reason, "model_context_window_exceeded") == 0) {
		return TAU_AI_STOP_LENGTH;
	}
	if (strcmp(reason, "tool_use") == 0) {
		return TAU_AI_STOP_TOOL_USE;
	}
	if (strcmp(reason, "refusal") == 0) {
		return TAU_AI_STOP_ERROR;
	}
	return TAU_AI_STOP_STOP;
}

static void update_usage(tau_ai_usage *usage, yyjson_val *obj) {
	uint64_t value;

	if (obj == NULL || !yyjson_is_obj(obj)) {
		return;
	}
	if (val_u64(obj, "input_tokens", &value)) {
		usage->input = value;
	}
	if (val_u64(obj, "output_tokens", &value)) {
		usage->output = value;
	}
	if (val_u64(obj, "cache_read_input_tokens", &value)) {
		usage->cache_read = value;
	}
	if (val_u64(obj, "cache_creation_input_tokens", &value)) {
		usage->cache_write = value;
	}
}

static bool parse_block_index(yyjson_val *root, size_t *index) {
	yyjson_val *value = obj_get(root, "index");
	int64_t number;

	if (value == NULL || !yyjson_is_int(value)) {
		return false;
	}
	number = yyjson_get_sint(value);
	if (number < 0 || (uint64_t)number > ANTHROPIC_MAX_BLOCK_INDEX) {
		return false;
	}
	*index = (size_t)number;
	return true;
}

static void handle_message_start(anthropic_stream *stream, yyjson_val *root) {
	yyjson_val *message = obj_get(root, "message");
	const char *id;
	yyjson_val *usage;

	if (message == NULL || !yyjson_is_obj(message)) {
		emit_error(stream, TAU_ERR_PROVIDER, "invalid message_start");
		return;
	}
	id = val_str(message, "id");
	if (id != NULL) {
		(void)tau_ai_message_set_response_id(&stream->message, id, NULL);
	}
	usage = obj_get(message, "usage");
	update_usage(&stream->message.usage, usage);
	ensure_started(stream);
}

static void handle_block_start(anthropic_stream *stream, yyjson_val *root) {
	yyjson_val *block = obj_get(root, "content_block");
	const char *type;
	size_t index;
	tau_ai_content *content;

	if (block == NULL || !yyjson_is_obj(block) || !parse_block_index(root, &index)) {
		emit_error(stream, TAU_ERR_PROVIDER, "invalid content_block_start");
		return;
	}
	ensure_started(stream);
	type = val_str(block, "type");
	if (type == NULL) {
		emit_error(stream, TAU_ERR_PROVIDER, "missing content block type");
		return;
	}
	if (strcmp(type, "text") == 0) {
		const char *initial = val_str(block, "text");
		content = ensure_content(stream, index, TAU_AI_CONTENT_TEXT, NULL);
		if (content == NULL) {
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return;
		}
		if (initial != NULL && initial[0] != '\0') {
			(void)tau_ai_content_set_text(content, initial, strlen(initial), NULL);
		}
		emit_simple(stream, TAU_AI_EVENT_TEXT_START, index, content->text, content->text_len, NULL);
	} else if (strcmp(type, "thinking") == 0) {
		const char *initial = val_str(block, "thinking");
		content = ensure_content(stream, index, TAU_AI_CONTENT_THINKING, NULL);
		if (content == NULL) {
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return;
		}
		if (initial != NULL && initial[0] != '\0') {
			(void)tau_ai_content_set_thinking(content, initial, strlen(initial), NULL, NULL);
		}
		emit_simple(stream, TAU_AI_EVENT_THINKING_START, index, content->text, content->text_len, NULL);
	} else if (strcmp(type, "tool_use") == 0) {
		const char *id = val_str(block, "id");
		const char *name = val_str(block, "name");
		yyjson_val *input = obj_get(block, "input");
		char *arguments = NULL;
		size_t arguments_len = 0;
		if (id == NULL || name == NULL) {
			emit_error(stream, TAU_ERR_PROVIDER, "invalid tool_use block");
			return;
		}
		if (input != NULL) {
			arguments = yyjson_val_write(input, YYJSON_WRITE_NOFLAG, &arguments_len);
		}
		content = ensure_content(stream, index, TAU_AI_CONTENT_TOOL_CALL, NULL);
		if (content == NULL) {
			free(arguments);
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return;
		}
		if (tau_ai_content_set_tool_call(content, id, name,
										 arguments != NULL ? arguments : "{}", NULL) != TAU_OK) {
			free(arguments);
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return;
		}
		free(arguments);
		emit_simple(stream, TAU_AI_EVENT_TOOLCALL_START, index, NULL, 0, content);
	} else if (strcmp(type, "redacted_thinking") == 0) {
		content = ensure_content(stream, index, TAU_AI_CONTENT_THINKING, NULL);
		if (content == NULL) {
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return;
		}
		emit_simple(stream, TAU_AI_EVENT_THINKING_START, index, content->text, content->text_len, NULL);
	}
}

static void handle_block_delta(anthropic_stream *stream, yyjson_val *root) {
	yyjson_val *delta = obj_get(root, "delta");
	const char *type;
	const char *text;
	size_t index;
	tau_ai_content *content;

	if (delta == NULL || !yyjson_is_obj(delta) || !parse_block_index(root, &index)) {
		emit_error(stream, TAU_ERR_PROVIDER, "invalid content_block_delta");
		return;
	}
	ensure_started(stream);
	type = val_str(delta, "type");
	if (type == NULL) {
		return;
	}
	if (strcmp(type, "text_delta") == 0) {
		tau_err append_err;
		text = val_str(delta, "text");
		content = ensure_content(stream, index, TAU_AI_CONTENT_TEXT, NULL);
		if (content == NULL) {
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return;
		}
		if (text == NULL) {
			return;
		}
		tau_err_clear(&append_err);
		if (!append_bytes(&content->text, &content->text_len, text, strlen(text), &append_err)) {
			emit_error(stream, append_err.code, append_err.message);
			return;
		}
		emit_simple(stream, TAU_AI_EVENT_TEXT_DELTA, index, text, strlen(text), NULL);
	} else if (strcmp(type, "thinking_delta") == 0) {
		tau_err append_err;
		text = val_str(delta, "thinking");
		content = ensure_content(stream, index, TAU_AI_CONTENT_THINKING, NULL);
		if (content == NULL) {
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return;
		}
		if (text == NULL) {
			return;
		}
		tau_err_clear(&append_err);
		if (!append_bytes(&content->text, &content->text_len, text, strlen(text), &append_err)) {
			emit_error(stream, append_err.code, append_err.message);
			return;
		}
		emit_simple(stream, TAU_AI_EVENT_THINKING_DELTA, index, text, strlen(text), NULL);
	} else if (strcmp(type, "input_json_delta") == 0) {
		tau_err append_err;
		text = val_str(delta, "partial_json");
		content = ensure_content(stream, index, TAU_AI_CONTENT_TOOL_CALL, NULL);
		if (content == NULL) {
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return;
		}
		if (text == NULL) {
			return;
		}
		if (content->arguments_json != NULL && strcmp(content->arguments_json, "{}") == 0) {
			content->arguments_json[0] = '\0';
		}
		tau_err_clear(&append_err);
		if (!append_bytes(&content->arguments_json, &content->text_len, text, strlen(text), &append_err)) {
			emit_error(stream, append_err.code, append_err.message);
			return;
		}
		emit_simple(stream, TAU_AI_EVENT_TOOLCALL_DELTA, index, text, strlen(text), content);
	} else if (strcmp(type, "signature_delta") == 0) {
		char *signature;
		text = val_str(delta, "signature");
		content = ensure_content(stream, index, TAU_AI_CONTENT_THINKING, NULL);
		if (content == NULL) {
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return;
		}
		if (text == NULL) {
			return;
		}
		signature = copy_string(text);
		if (signature == NULL) {
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return;
		}
		free(content->signature);
		content->signature = signature;
	}
}

static void handle_block_stop(anthropic_stream *stream, yyjson_val *root) {
	size_t index;
	tau_ai_content *content;

	if (!parse_block_index(root, &index) || index >= stream->message.content_len) {
		return;
	}
	content = &stream->message.content[index];
	switch (content->type) {
	case TAU_AI_CONTENT_TEXT:
		emit_simple(stream, TAU_AI_EVENT_TEXT_END, index, content->text, content->text_len, NULL);
		break;
	case TAU_AI_CONTENT_THINKING:
		emit_simple(stream, TAU_AI_EVENT_THINKING_END, index, content->text, content->text_len, NULL);
		break;
	case TAU_AI_CONTENT_TOOL_CALL:
		emit_simple(stream, TAU_AI_EVENT_TOOLCALL_END, index, NULL, 0, content);
		break;
	case TAU_AI_CONTENT_IMAGE:
	case TAU_AI_CONTENT_TOOL_RESULT:
		break;
	}
}

static void handle_message_delta(anthropic_stream *stream, yyjson_val *root) {
	yyjson_val *delta = obj_get(root, "delta");
	yyjson_val *usage = obj_get(root, "usage");

	if (delta != NULL && yyjson_is_obj(delta)) {
		const char *reason = val_str(delta, "stop_reason");
		if (reason != NULL) {
			stream->message.stop_reason = map_stop_reason(reason);
		}
	}
	update_usage(&stream->message.usage, usage);
}

static void handle_provider_error(anthropic_stream *stream, yyjson_val *root) {
	yyjson_val *error = obj_get(root, "error");
	const char *message = NULL;

	if (error != NULL) {
		message = val_str(error, "message");
	}
	emit_error(stream, TAU_ERR_PROVIDER, message != NULL ? message : "provider error");
}

static void on_sse_event(const char *event, const char *data, size_t data_len, void *ctx) {
	anthropic_stream *stream = (anthropic_stream *)ctx;
	yyjson_doc *doc;
	yyjson_val *root;
	const char *type;

	if (stream->finished) {
		return;
	}
	doc = read_json(data, data_len);
	if (doc == NULL) {
		emit_error(stream, TAU_ERR_PROVIDER, "invalid SSE JSON");
		return;
	}
	root = yyjson_doc_get_root(doc);
	type = event != NULL && event[0] != '\0' ? event : val_str(root, "type");
	if (type == NULL) {
		yyjson_doc_free(doc);
		return;
	}
	if (strcmp(type, "message_start") == 0) {
		handle_message_start(stream, root);
	} else if (strcmp(type, "content_block_start") == 0) {
		handle_block_start(stream, root);
	} else if (strcmp(type, "content_block_delta") == 0) {
		handle_block_delta(stream, root);
	} else if (strcmp(type, "content_block_stop") == 0) {
		handle_block_stop(stream, root);
	} else if (strcmp(type, "message_delta") == 0) {
		handle_message_delta(stream, root);
	} else if (strcmp(type, "message_stop") == 0) {
		emit_done(stream);
	} else if (strcmp(type, "error") == 0) {
		handle_provider_error(stream, root);
	}
	yyjson_doc_free(doc);
}

static void on_body(const char *data, size_t len, void *ctx) {
	anthropic_stream *stream = (anthropic_stream *)ctx;
	tau_err err;

	if (stream->finished) {
		return;
	}
	tau_err_clear(&err);
	if (tau_str_append(&stream->raw_body, data, len, &err) != TAU_OK) {
		emit_error(stream, err.code, err.message);
		return;
	}
	if (tau_sse_feed(&stream->sse, data, len, &err) != TAU_OK) {
		emit_error(stream, TAU_ERR_PROVIDER, err.message);
	}
}

static void on_complete(long status, const tau_err *err, void *ctx) {
	anthropic_stream *stream = (anthropic_stream *)ctx;

	if (stream->finished) {
		return;
	}
	if (err != NULL && err->code != TAU_OK) {
		emit_error(stream, err->code, err->message);
		return;
	}
	if (status >= 400) {
		yyjson_doc *doc = stream->raw_body.len != 0
						 ? read_json(stream->raw_body.data, stream->raw_body.len)
						 : NULL;
		const char *message = NULL;
		if (doc != NULL) {
			yyjson_val *root = yyjson_doc_get_root(doc);
			yyjson_val *error = obj_get(root, "error");
			if (error != NULL) {
				message = val_str(error, "message");
			}
			if (message == NULL) {
				message = val_str(root, "message");
			}
		}
		if (message == NULL && stream->raw_body.len != 0) {
			message = tau_str_cstr(&stream->raw_body);
		}
		emit_error(stream, TAU_ERR_PROVIDER, message != NULL ? message : "HTTP error");
		if (doc != NULL) {
			yyjson_doc_free(doc);
		}
		return;
	}
	{
		tau_err sse_err;
		tau_err_clear(&sse_err);
		if (tau_sse_end(&stream->sse, &sse_err) != TAU_OK) {
			emit_error(stream, TAU_ERR_PROVIDER, sse_err.message);
			return;
		}
	}
	if (stream->finished) {
		return;
	}
	emit_error(stream, TAU_ERR_PROVIDER, "stream ended before message_stop");
}

static int append_system(tau_str *system, const tau_ai_message *message, tau_err *err) {
	size_t i;

	for (i = 0; i < message->content_len; i++) {
		const tau_ai_content *content = &message->content[i];
		if (content->type != TAU_AI_CONTENT_TEXT || content->text == NULL) {
			continue;
		}
		if (system->len != 0 && tau_str_append_cstr(system, "\n\n", err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		if (tau_str_append(system, content->text, content->text_len, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	return TAU_OK;
}

static yyjson_mut_val *build_image_block(yyjson_mut_doc *doc, const tau_ai_content *content,
										  tau_err *err) {
	yyjson_mut_val *block;
	yyjson_mut_val *source;
	tau_str encoded;
	tau_err local_err;

	if (content->mime_type == NULL || content->data == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "anthropic", "invalid image content");
		return NULL;
	}
	tau_str_init(&encoded);
	tau_err_clear(&local_err);
	if (tau_base64_encode(content->data, content->data_len, &encoded, &local_err) != TAU_OK) {
		tau_str_free(&encoded);
		(void)local_err;
		tau_err_set(err, TAU_ERR_INVALID, "anthropic", "failed to encode image");
		return NULL;
	}
	block = yyjson_mut_obj(doc);
	source = yyjson_mut_obj(doc);
	if (block == NULL || source == NULL) {
		tau_str_free(&encoded);
		tau_err_set(err, TAU_ERR_NOMEM, "anthropic", "out of memory");
		return NULL;
	}
	yyjson_mut_obj_add_strcpy(doc, block, "type", "image");
	yyjson_mut_obj_add_strcpy(doc, source, "type", "base64");
	yyjson_mut_obj_add_strcpy(doc, source, "media_type", content->mime_type);
	yyjson_mut_obj_add_strcpy(doc, source, "data", tau_str_cstr(&encoded));
	yyjson_mut_obj_add_val(doc, block, "source", source);
	tau_str_free(&encoded);
	return block;
}

static yyjson_mut_val *build_tool_call_block(yyjson_mut_doc *doc, const tau_ai_content *content) {
	yyjson_mut_val *block = yyjson_mut_obj(doc);
	yyjson_doc *arguments_doc = NULL;
	yyjson_val *arguments = NULL;

	if (block == NULL) {
		return NULL;
	}
	yyjson_mut_obj_add_strcpy(doc, block, "type", "tool_use");
	yyjson_mut_obj_add_strcpy(doc, block, "id", content->tool_call_id != NULL ? content->tool_call_id : "");
	yyjson_mut_obj_add_strcpy(doc, block, "name", content->tool_name != NULL ? content->tool_name : "");
	if (content->arguments_json != NULL) {
		arguments_doc = read_json(content->arguments_json, strlen(content->arguments_json));
		if (arguments_doc != NULL) {
			arguments = yyjson_doc_get_root(arguments_doc);
		}
	}
	if (arguments != NULL && yyjson_is_obj(arguments)) {
		yyjson_mut_val *copy = yyjson_val_mut_copy(doc, arguments);
		if (copy != NULL) {
			yyjson_mut_obj_add_val(doc, block, "input", copy);
		}
	}
	if (yyjson_mut_obj_get(block, "input") == NULL) {
		yyjson_mut_obj_add_val(doc, block, "input", yyjson_mut_obj(doc));
	}
	if (arguments_doc != NULL) {
		yyjson_doc_free(arguments_doc);
	}
	return block;
}

static yyjson_mut_val *build_tool_result_block(yyjson_mut_doc *doc, const tau_ai_content *content) {
	yyjson_mut_val *block = yyjson_mut_obj(doc);

	if (block == NULL) {
		return NULL;
	}
	yyjson_mut_obj_add_strcpy(doc, block, "type", "tool_result");
	yyjson_mut_obj_add_strcpy(doc, block, "tool_use_id",
							  content->tool_call_id != NULL ? content->tool_call_id : "");
	if (content->text != NULL) {
		yyjson_mut_obj_add_strcpy(doc, block, "content", content->text);
	}
	if (content->is_error) {
		yyjson_mut_obj_add_bool(doc, block, "is_error", true);
	}
	return block;
}

static yyjson_mut_val *build_content_block(yyjson_mut_doc *doc, const tau_ai_content *content,
											tau_err *err) {
	yyjson_mut_val *block;

	switch (content->type) {
	case TAU_AI_CONTENT_TEXT:
		block = yyjson_mut_obj(doc);
		if (block == NULL) {
			break;
		}
		yyjson_mut_obj_add_strcpy(doc, block, "type", "text");
		yyjson_mut_obj_add_strcpy(doc, block, "text", content->text != NULL ? content->text : "");
		return block;
	case TAU_AI_CONTENT_IMAGE:
		return build_image_block(doc, content, err);
	case TAU_AI_CONTENT_TOOL_CALL:
		return build_tool_call_block(doc, content);
	case TAU_AI_CONTENT_TOOL_RESULT:
		return build_tool_result_block(doc, content);
	case TAU_AI_CONTENT_THINKING:
		return NULL;
	}
	return NULL;
}

static uint32_t thinking_budget_for_level(const char *level) {
	if (level == NULL || level[0] == '\0' || strcmp(level, "off") == 0) {
		return 0;
	}
	if (strcmp(level, "minimal") == 0) {
		return 1024;
	}
	if (strcmp(level, "low") == 0) {
		return 2048;
	}
	if (strcmp(level, "medium") == 0) {
		return 8192;
	}
	if (strcmp(level, "high") == 0 || strcmp(level, "xhigh") == 0 ||
		strcmp(level, "max") == 0) {
		return 16384;
	}
	return 0;
}

static int build_request(const tau_ai_anthropic_options *options, tau_str *out, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *messages;
	yyjson_mut_val *thinking;
	uint32_t max_tokens;
	uint32_t thinking_budget;
	size_t i;
	char *text;
	size_t len = 0;
	int rc = TAU_OK;

	doc = yyjson_mut_doc_new(NULL);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "anthropic", "out of memory building request");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	messages = yyjson_mut_arr(doc);
	if (root == NULL || messages == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "anthropic", "out of memory building request");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	yyjson_mut_obj_add_strcpy(doc, root, "model", options->model);
	max_tokens = options->max_tokens != 0 ? options->max_tokens : ANTHROPIC_DEFAULT_MAX_TOKENS;
	thinking_budget = thinking_budget_for_level(options->thinking_level);
	if (thinking_budget != 0) {
		if (max_tokens <= 1024u) {
			thinking_budget = 0;
		} else if (thinking_budget > max_tokens - 1024u) {
			thinking_budget = max_tokens - 1024u;
		}
	}
	yyjson_mut_obj_add_uint(doc, root, "max_tokens", max_tokens);
	yyjson_mut_obj_add_bool(doc, root, "stream", true);
	if (options->has_temperature) {
		yyjson_mut_obj_add_real(doc, root, "temperature", options->temperature);
	}
	if (thinking_budget != 0) {
		thinking = yyjson_mut_obj(doc);
		if (thinking == NULL) {
			yyjson_mut_doc_free(doc);
			tau_err_set(err, TAU_ERR_NOMEM, "anthropic", "out of memory building request");
			return TAU_ERR_NOMEM;
		}
		yyjson_mut_obj_add_strcpy(doc, thinking, "type", "enabled");
		yyjson_mut_obj_add_uint(doc, thinking, "budget_tokens", thinking_budget);
		yyjson_mut_obj_add_strcpy(doc, thinking, "display", "summarized");
		yyjson_mut_obj_add_val(doc, root, "thinking", thinking);
	}

	/* Build the system prompt separately, including the caller's convenience field. */
	{
		tau_str system;
		tau_str_init(&system);
		if (options->system_prompt != NULL && tau_str_append_cstr(&system, options->system_prompt, err) != TAU_OK) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			tau_str_free(&system);
			yyjson_mut_doc_free(doc);
			return rc;
		}
		for (i = 0; i < options->message_len; i++) {
			if (options->messages[i].role == TAU_AI_ROLE_SYSTEM) {
				if (append_system(&system, &options->messages[i], err) != TAU_OK) {
					rc = err != NULL ? err->code : TAU_ERR_NOMEM;
					tau_str_free(&system);
					yyjson_mut_doc_free(doc);
					return rc;
				}
			}
		}
		if (system.len != 0) {
			yyjson_mut_obj_add_strcpy(doc, root, "system", tau_str_cstr(&system));
		}
		tau_str_free(&system);
	}

	for (i = 0; i < options->message_len; i++) {
		const tau_ai_message *message = &options->messages[i];
		yyjson_mut_val *message_obj;
		yyjson_mut_val *content_array;
		size_t j;
		bool has_content = false;

		if (message->role == TAU_AI_ROLE_SYSTEM) {
			continue;
		}
		message_obj = yyjson_mut_obj(doc);
		content_array = yyjson_mut_arr(doc);
		if (message_obj == NULL || content_array == NULL) {
			rc = TAU_ERR_NOMEM;
			tau_err_set(err, rc, "anthropic", "out of memory building request");
			yyjson_mut_doc_free(doc);
			return rc;
		}
		yyjson_mut_obj_add_strcpy(doc, message_obj, "role",
								  message->role == TAU_AI_ROLE_ASSISTANT ? "assistant" : "user");
		for (j = 0; j < message->content_len; j++) {
			yyjson_mut_val *block;
			tau_err block_err;
			if (message->content[j].type == TAU_AI_CONTENT_THINKING) {
				continue;
			}
			tau_err_clear(&block_err);
			block = build_content_block(doc, &message->content[j], &block_err);
			if (block == NULL) {
				rc = block_err.code != TAU_OK ? block_err.code : TAU_ERR_NOMEM;
				tau_err_set(err, rc, "anthropic", "%s",
							block_err.message[0] != '\0' ? block_err.message
																 : "failed to build content block");
				yyjson_mut_doc_free(doc);
				return rc;
			}
			yyjson_mut_arr_append(content_array, block);
			has_content = true;
		}
		if (!has_content) {
			continue;
		}
		yyjson_mut_obj_add_val(doc, message_obj, "content", content_array);
		yyjson_mut_arr_append(messages, message_obj);
	}
	if (yyjson_mut_arr_size(messages) == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "anthropic", "request has no messages");
		yyjson_mut_doc_free(doc);
		return TAU_ERR_INVALID;
	}
	yyjson_mut_obj_add_val(doc, root, "messages", messages);
	text = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &len);
	if (text == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "anthropic", "failed to serialize request");
		yyjson_mut_doc_free(doc);
		return TAU_ERR_JSON;
	}
	rc = tau_str_set(out, text, len, err);
	free(text);
	yyjson_mut_doc_free(doc);
	return rc;
}

static char *build_url(const char *base_url) {
	const char *base = base_url != NULL ? base_url : ANTHROPIC_DEFAULT_BASE_URL;
	size_t len = strlen(base);
	bool slash = len != 0 && base[len - 1] == '/';
	const char *suffix = slash ? "v1/messages" : "/v1/messages";
	size_t suffix_len = strlen(suffix);
	char *url = (char *)malloc(len + suffix_len + 1);

	if (url == NULL) {
		return NULL;
	}
	memcpy(url, base, len);
	memcpy(url + len, suffix, suffix_len + 1);
	return url;
}

int tau_ai_anthropic_stream(const tau_ai_anthropic_options *options, tau_err *err) {
	anthropic_stream stream;
	tau_http_request request;
	tau_http_callbacks callbacks;
	tau_sse_callbacks sse_callbacks;
	tau_str body;
	char auth_header[1024];
	const char *headers[6];
	char *url;
	int rc;
	int header_len;

	if (options == NULL || options->model == NULL || options->api_key == NULL ||
		options->on_event == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "anthropic", "missing model, API key, or callback");
		return TAU_ERR_INVALID;
	}
	if (options->message_len != 0 && options->messages == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "anthropic", "null message array");
		return TAU_ERR_INVALID;
	}
	memset(&stream, 0, sizeof(stream));
	stream.cb = options->on_event;
	stream.userdata = options->ctx;
	stream.result = TAU_OK;
	tau_str_init(&stream.raw_body);
	tau_str_init(&body);
	tau_ai_message_init(&stream.message, TAU_AI_ROLE_ASSISTANT, (int64_t)tau_now_ms());
	if (tau_ai_message_set_meta(&stream.message, "anthropic", options->model, err) != TAU_OK) {
		tau_ai_message_free(&stream.message);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (build_request(options, &body, err) != TAU_OK) {
		tau_ai_message_free(&stream.message);
		tau_str_free(&body);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	url = build_url(options->base_url);
	if (url == NULL) {
		tau_ai_message_free(&stream.message);
		tau_str_free(&body);
		tau_err_set(err, TAU_ERR_NOMEM, "anthropic", "out of memory building URL");
		return TAU_ERR_NOMEM;
	}
	if (tau_sched_init(&stream.sched, err) != TAU_OK) {
		free(url);
		tau_ai_message_free(&stream.message);
		tau_str_free(&body);
		return err != NULL ? err->code : TAU_ERR_STATE;
	}
	stream.sched_ready = true;
	if (tau_http_init(&stream.http, &stream.sched, err) != TAU_OK) {
		free(url);
		tau_sched_free(&stream.sched);
		tau_ai_message_free(&stream.message);
		tau_str_free(&body);
		return err != NULL ? err->code : TAU_ERR_STATE;
	}
	memset(&sse_callbacks, 0, sizeof(sse_callbacks));
	sse_callbacks.on_event = on_sse_event;
	if (tau_sse_init(&stream.sse, &sse_callbacks, &stream, TAU_SSE_DEFAULT_MAX_LINE,
					 TAU_SSE_DEFAULT_MAX_EVENT, err) != TAU_OK) {
		free(url);
		tau_http_free(&stream.http);
		tau_sched_free(&stream.sched);
		tau_ai_message_free(&stream.message);
		tau_str_free(&body);
		return err != NULL ? err->code : TAU_ERR_STATE;
	}
	memset(&callbacks, 0, sizeof(callbacks));
	callbacks.on_body = on_body;
	callbacks.on_complete = on_complete;
	memset(&request, 0, sizeof(request));
	request.method = "POST";
	request.url = url;
	header_len = snprintf(auth_header, sizeof(auth_header), "x-api-key: %s", options->api_key);
	if (header_len < 0 || header_len >= (int)sizeof(auth_header)) {
		free(url);
		tau_sse_free(&stream.sse);
		tau_http_free(&stream.http);
		tau_sched_free(&stream.sched);
		tau_ai_message_free(&stream.message);
		tau_str_free(&body);
		tau_err_set(err, TAU_ERR_INVALID, "anthropic", "API key header is too long");
		return TAU_ERR_INVALID;
	}
	headers[0] = "content-type: application/json";
	headers[1] = "accept: text/event-stream";
	headers[2] = "anthropic-version: 2023-06-01";
	headers[3] = auth_header;
	headers[4] = NULL;
	request.headers = headers;
	request.body = body.data;
	request.body_len = body.len;
	request.connect_timeout_ms = 10000;
	request.total_timeout_ms = options->timeout_ms != 0 ? (long)options->timeout_ms
													   : (long)ANTHROPIC_DEFAULT_TIMEOUT_MS;
	request.follow_redirects = false;
	request.user_agent = "tau/0.1.0";
	stream.handle = tau_http_start(&stream.http, &request, &callbacks, &stream, err);
	if (stream.handle == NULL) {
		free(url);
		tau_sse_free(&stream.sse);
		tau_http_free(&stream.http);
		tau_sched_free(&stream.sched);
		tau_ai_message_free(&stream.message);
		tau_str_free(&body);
		return err != NULL ? err->code : TAU_ERR_STATE;
	}
	while (!stream.finished) {
		rc = tau_sched_run(&stream.sched);
		if (rc != TAU_OK) {
			if (!stream.finished) {
				emit_error(&stream, rc, "scheduler stopped");
			}
			break;
		}
	}
	free(url);
	tau_http_handle_free(stream.handle);
	tau_sse_free(&stream.sse);
	tau_http_free(&stream.http);
	tau_sched_free(&stream.sched);
	tau_ai_message_free(&stream.message);
	tau_str_free(&stream.raw_body);
	tau_str_free(&body);
	return stream.result;
}
