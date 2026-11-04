#include "ai/openai.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai/retry.h"
#include "core/base64.h"
#include "core/http.h"
#include "core/sched.h"
#include "core/sse.h"
#include "core/str.h"
#include "platform/time.h"
#include "yyjson.h"

#define OPENAI_DEFAULT_BASE_URL "https://api.openai.com/v1"
#define OPENAI_DEFAULT_MAX_TOKENS 1024u
#define OPENAI_DEFAULT_TIMEOUT_MS 120000u
#define OPENAI_MAX_TOOL_CALLS 16u

typedef struct {
	tau_sched sched;
	tau_http_client http;
	tau_http_handle *handle;
	tau_sse sse;
	tau_ai_message message;
	tau_str raw_body;
	tau_ai_event_cb cb;
	void *userdata;
	bool (*should_abort)(void *ctx);
	void *abort_ctx;
	tau_err_code result;
	tau_err last_error;
	tau_ai_retry_headers retry_headers;
	long status;
	size_t text_index;
	size_t thinking_index;
	size_t tool_indices[OPENAI_MAX_TOOL_CALLS];
	bool tool_open[OPENAI_MAX_TOOL_CALLS];
	bool sched_ready;
	bool finished;
	bool started;
	bool text_open;
	bool thinking_open;
} openai_stream;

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
		tau_err_set(err, TAU_ERR_NOMEM, "openai", "content is too large");
		return false;
	}
	total = *len + add;
	next = (char *)realloc(*slot, total + 1);
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory growing content");
		return false;
	}
	memcpy(next + *len, data, add);
	next[total] = '\0';
	*slot = next;
	*len = total;
	return true;
}

static void emit_simple(openai_stream *stream, tau_ai_event_type type, size_t index,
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

static void ensure_started(openai_stream *stream) {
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

static void emit_done(openai_stream *stream) {
	tau_ai_event event;
	size_t i;

	if (stream->finished) {
		return;
	}
	ensure_started(stream);
	if (stream->text_open) {
		tau_ai_content *content = &stream->message.content[stream->text_index];
		emit_simple(stream, TAU_AI_EVENT_TEXT_END, stream->text_index, content->text,
					content->text_len, NULL);
		stream->text_open = false;
	}
	if (stream->thinking_open) {
		tau_ai_content *content = &stream->message.content[stream->thinking_index];
		emit_simple(stream, TAU_AI_EVENT_THINKING_END, stream->thinking_index, content->text,
					content->text_len, NULL);
		stream->thinking_open = false;
	}
	for (i = 0; i < OPENAI_MAX_TOOL_CALLS; i++) {
		if (stream->tool_open[i]) {
			tau_ai_content *content = &stream->message.content[stream->tool_indices[i]];
			if (content->arguments_json == NULL || content->arguments_json[0] == '\0') {
				(void)tau_ai_content_set_tool_call(content, content->tool_call_id, content->tool_name,
															   "{}", NULL);
			}
			emit_simple(stream, TAU_AI_EVENT_TOOLCALL_END, stream->tool_indices[i], NULL, 0, content);
			stream->tool_open[i] = false;
		}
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

static void emit_error(openai_stream *stream, tau_err_code code, const char *message) {
	if (stream->finished) {
		return;
	}
	(void)tau_ai_message_set_error(&stream->message, message, NULL);
	stream->message.stop_reason = TAU_AI_STOP_ERROR;
	tau_err_set(&stream->last_error, code, "openai", "%s",
				message != NULL ? message : "provider error");
	stream->finished = true;
	stream->result = code;
	if (stream->sched_ready) {
		tau_sched_stop(&stream->sched);
	}
}

/*
 * See the Anthropic adapter: error events are emitted by the retry loop so a
 * discarded attempt never leaks stale events to the caller.
 */
static void notify_error(tau_ai_message *message, const tau_err *error, tau_ai_event_cb cb,
						 void *ctx) {
	tau_ai_event event;

	if (message->stop_reason == TAU_AI_STOP_PENDING) {
		message->stop_reason = TAU_AI_STOP_ERROR;
	}
	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_ERROR;
	event.message = message;
	event.partial = message;
	event.reason = message->stop_reason;
	event.error = error;
	cb(&event, ctx);
}

static bool check_abort(openai_stream *stream) {
	if (stream->finished || stream->should_abort == NULL ||
		!stream->should_abort(stream->abort_ctx)) {
		return false;
	}
	emit_error(stream, TAU_ERR_CANCELED, "Operation aborted");
	return true;
}

static tau_ai_stop_reason map_finish_reason(const char *reason) {
	if (reason == NULL) {
		return TAU_AI_STOP_PENDING;
	}
	if (strcmp(reason, "length") == 0) {
		return TAU_AI_STOP_LENGTH;
	}
	if (strcmp(reason, "tool_calls") == 0 || strcmp(reason, "function_call") == 0) {
		return TAU_AI_STOP_TOOL_USE;
	}
	if (strcmp(reason, "content_filter") == 0) {
		return TAU_AI_STOP_ERROR;
	}
	return TAU_AI_STOP_STOP;
}

static void update_usage(tau_ai_usage *usage, yyjson_val *root) {
	yyjson_val *details;
	uint64_t value;

	if (root == NULL || !yyjson_is_obj(root)) {
		return;
	}
	if (val_u64(root, "prompt_tokens", &value)) {
		usage->input = value;
	}
	if (val_u64(root, "completion_tokens", &value)) {
		usage->output = value;
	}
	details = obj_get(root, "prompt_tokens_details");
	if (details != NULL && yyjson_is_obj(details) && val_u64(details, "cached_tokens", &value)) {
		usage->cache_read = value;
	}
}

static tau_ai_content *append_content(openai_stream *stream, tau_ai_content_type type,
									  size_t *index, tau_err *err) {
	tau_ai_content *content = tau_ai_message_add(&stream->message, type, err);

	if (content == NULL) {
		return NULL;
	}
	*index = stream->message.content_len - 1;
	return content;
}

static bool open_text(openai_stream *stream) {
	tau_ai_content *content;

	if (stream->text_open) {
		return true;
	}
	content = append_content(stream, TAU_AI_CONTENT_TEXT, &stream->text_index, NULL);
	if (content == NULL) {
		return false;
	}
	(void)tau_ai_content_set_text(content, "", 0, NULL);
	stream->text_open = true;
	emit_simple(stream, TAU_AI_EVENT_TEXT_START, stream->text_index, content->text,
				content->text_len, NULL);
	return true;
}

static bool open_thinking(openai_stream *stream) {
	tau_ai_content *content;

	if (stream->thinking_open) {
		return true;
	}
	content = append_content(stream, TAU_AI_CONTENT_THINKING, &stream->thinking_index, NULL);
	if (content == NULL) {
		return false;
	}
	(void)tau_ai_content_set_thinking(content, "", 0, NULL, NULL);
	stream->thinking_open = true;
	emit_simple(stream, TAU_AI_EVENT_THINKING_START, stream->thinking_index, content->text,
				content->text_len, NULL);
	return true;
}

static bool open_tool(openai_stream *stream, size_t slot, const char *id, const char *name) {
	tau_ai_content *content;

	content = append_content(stream, TAU_AI_CONTENT_TOOL_CALL, &stream->tool_indices[slot], NULL);
	if (content == NULL) {
		return false;
	}
	if (tau_ai_content_set_tool_call(content, id != NULL ? id : "", name != NULL ? name : "",
									 "", NULL) != TAU_OK) {
		return false;
	}
	stream->tool_open[slot] = true;
	emit_simple(stream, TAU_AI_EVENT_TOOLCALL_START, stream->tool_indices[slot], NULL, 0, content);
	return true;
}

static void update_tool_identity(openai_stream *stream, size_t slot, const char *id,
								 const char *name) {
	tau_ai_content *content;

	if (!stream->tool_open[slot] || (id == NULL && name == NULL)) {
		return;
	}
	content = &stream->message.content[stream->tool_indices[slot]];
	(void)tau_ai_content_set_tool_call(content,
									  id != NULL ? id : content->tool_call_id,
									  name != NULL ? name : content->tool_name,
									  content->arguments_json != NULL ? content->arguments_json : "",
									  NULL);
}

static bool handle_tool_calls(openai_stream *stream, yyjson_val *tool_calls) {
	size_t count;
	size_t i;

	if (tool_calls == NULL || !yyjson_is_arr(tool_calls)) {
		return true;
	}
	count = yyjson_arr_size(tool_calls);
	for (i = 0; i < count; i++) {
		yyjson_val *item = yyjson_arr_get(tool_calls, i);
		yyjson_val *function;
		yyjson_val *index_value;
		const char *id;
		const char *name;
		const char *arguments;
		size_t slot;
		tau_ai_content *content;
		tau_err append_err;

		if (item == NULL || !yyjson_is_obj(item)) {
			continue;
		}
		index_value = obj_get(item, "index");
		if (index_value != NULL && yyjson_is_int(index_value) && yyjson_get_sint(index_value) >= 0) {
			slot = (size_t)yyjson_get_sint(index_value);
		} else {
			slot = i;
		}
		if (slot >= OPENAI_MAX_TOOL_CALLS) {
			emit_error(stream, TAU_ERR_PROVIDER, "too many tool calls");
			return false;
		}
		id = val_str(item, "id");
		function = obj_get(item, "function");
		name = val_str(function, "name");
		arguments = val_str(function, "arguments");
		if (!stream->tool_open[slot]) {
			if (!open_tool(stream, slot, id, name)) {
				emit_error(stream, TAU_ERR_NOMEM, "out of memory");
				return false;
			}
		} else {
			update_tool_identity(stream, slot, id, name);
		}
		content = &stream->message.content[stream->tool_indices[slot]];
		if (arguments != NULL && arguments[0] != '\0') {
			tau_err_clear(&append_err);
			if (!append_bytes(&content->arguments_json, &content->text_len, arguments,
							  strlen(arguments), &append_err)) {
				emit_error(stream, append_err.code, append_err.message);
				return false;
			}
			emit_simple(stream, TAU_AI_EVENT_TOOLCALL_DELTA, stream->tool_indices[slot], arguments,
						strlen(arguments), content);
		}
	}
	return true;
}

static void handle_delta(openai_stream *stream, yyjson_val *delta) {
	const char *text;
	const char *reasoning;
	tau_ai_content *content;
	tau_err append_err;

	if (delta == NULL || !yyjson_is_obj(delta)) {
		return;
	}
	text = val_str(delta, "content");
	if (text != NULL) {
		if (!open_text(stream)) {
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return;
		}
		if (text[0] != '\0') {
			content = &stream->message.content[stream->text_index];
			tau_err_clear(&append_err);
			if (!append_bytes(&content->text, &content->text_len, text, strlen(text), &append_err)) {
				emit_error(stream, append_err.code, append_err.message);
				return;
			}
			emit_simple(stream, TAU_AI_EVENT_TEXT_DELTA, stream->text_index, text, strlen(text), NULL);
		}
	}
	reasoning = val_str(delta, "reasoning_content");
	if (reasoning == NULL) {
		reasoning = val_str(delta, "reasoning");
	}
	if (reasoning != NULL) {
		if (!open_thinking(stream)) {
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return;
		}
		if (reasoning[0] != '\0') {
			content = &stream->message.content[stream->thinking_index];
			tau_err_clear(&append_err);
			if (!append_bytes(&content->text, &content->text_len, reasoning, strlen(reasoning),
							  &append_err)) {
				emit_error(stream, append_err.code, append_err.message);
				return;
			}
			emit_simple(stream, TAU_AI_EVENT_THINKING_DELTA, stream->thinking_index, reasoning,
						strlen(reasoning), NULL);
		}
	}
	if (!handle_tool_calls(stream, obj_get(delta, "tool_calls"))) {
		return;
	}
}

static void handle_chunk(openai_stream *stream, yyjson_val *root) {
	const char *id;
	yyjson_val *choices;
	size_t i;
	size_t count;

	id = val_str(root, "id");
	if (id != NULL && stream->message.response_id == NULL) {
		(void)tau_ai_message_set_response_id(&stream->message, id, NULL);
	}
	update_usage(&stream->message.usage, obj_get(root, "usage"));
	choices = obj_get(root, "choices");
	if (choices == NULL || !yyjson_is_arr(choices)) {
		return;
	}
	count = yyjson_arr_size(choices);
	for (i = 0; i < count; i++) {
		yyjson_val *choice = yyjson_arr_get(choices, i);
		const char *finish;
		if (choice == NULL || !yyjson_is_obj(choice)) {
			continue;
		}
		ensure_started(stream);
		handle_delta(stream, obj_get(choice, "delta"));
		finish = val_str(choice, "finish_reason");
		if (finish != NULL) {
			stream->message.stop_reason = map_finish_reason(finish);
		}
	}
}

static void on_sse_event(const char *event, const char *data, size_t data_len, void *ctx) {
	openai_stream *stream = (openai_stream *)ctx;
	yyjson_doc *doc;
	yyjson_val *root;
	yyjson_val *error;
	const char *message;

	(void)event;
	if (check_abort(stream) || stream->finished) {
		return;
	}
	if (data_len == 6 && memcmp(data, "[DONE]", 6) == 0) {
		emit_done(stream);
		return;
	}
	doc = read_json(data, data_len);
	if (doc == NULL) {
		emit_error(stream, TAU_ERR_PROVIDER, "invalid SSE JSON");
		return;
	}
	root = yyjson_doc_get_root(doc);
	error = obj_get(root, "error");
	if (error != NULL) {
		message = val_str(error, "message");
		emit_error(stream, TAU_ERR_PROVIDER, message != NULL ? message : "provider error");
		yyjson_doc_free(doc);
		return;
	}
	handle_chunk(stream, root);
	yyjson_doc_free(doc);
	(void)check_abort(stream);
}

static void on_body(const char *data, size_t len, void *ctx) {
	openai_stream *stream = (openai_stream *)ctx;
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

static void on_headers(const char *data, size_t len, void *ctx) {
	openai_stream *stream = (openai_stream *)ctx;

	tau_ai_retry_headers_capture(&stream->retry_headers, data, len);
}

static void on_complete(long status, const tau_err *err, void *ctx) {
	openai_stream *stream = (openai_stream *)ctx;

	if (stream->finished) {
		return;
	}
	stream->status = status;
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
	emit_error(stream, TAU_ERR_PROVIDER, "stream ended before [DONE]");
}

static int join_text(const tau_ai_message *message, tau_str *out, tau_err *err) {
	size_t i;

	for (i = 0; i < message->content_len; i++) {
		const tau_ai_content *content = &message->content[i];
		if (content->type != TAU_AI_CONTENT_TEXT || content->text == NULL) {
			continue;
		}
		if (out->len != 0 && tau_str_append_cstr(out, "\n", err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		if (tau_str_append(out, content->text, content->text_len, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	return TAU_OK;
}

static int build_image_url(const tau_ai_content *content, tau_str *out, tau_err *err) {
	tau_str encoded;
	tau_err local_err;
	int rc;

	if (content->mime_type == NULL || content->data == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "openai", "invalid image content");
		return TAU_ERR_INVALID;
	}
	tau_str_init(&encoded);
	tau_err_clear(&local_err);
	rc = tau_base64_encode(content->data, content->data_len, &encoded, &local_err);
	if (rc != TAU_OK) {
		tau_str_free(&encoded);
		tau_err_set(err, rc, "openai", "%s", local_err.message);
		return rc;
	}
	if (tau_str_append_cstr(out, "data:", err) != TAU_OK ||
		tau_str_append_cstr(out, content->mime_type, err) != TAU_OK ||
		tau_str_append_cstr(out, ";base64,", err) != TAU_OK ||
		tau_str_append(out, encoded.data, encoded.len, err) != TAU_OK) {
		tau_str_free(&encoded);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	tau_str_free(&encoded);
	return TAU_OK;
}

static int append_system_message(yyjson_mut_doc *doc, yyjson_mut_val *messages, const char *text,
								 tau_err *err) {
	yyjson_mut_val *message = yyjson_mut_obj(doc);

	if (message == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_obj_add_strcpy(doc, message, "role", "system");
	yyjson_mut_obj_add_strcpy(doc, message, "content", text);
	yyjson_mut_arr_append(messages, message);
	return TAU_OK;
}

static int append_user_message(yyjson_mut_doc *doc, yyjson_mut_val *messages,
							   const tau_ai_message *message, tau_err *err) {
	tau_str text;
	yyjson_mut_val *message_obj;
	yyjson_mut_val *content_array;
	size_t i;
	bool has_image = false;
	bool has_text = false;
	int rc;

	tau_str_init(&text);
	for (i = 0; i < message->content_len; i++) {
		if (message->content[i].type == TAU_AI_CONTENT_IMAGE) {
			has_image = true;
		}
	}
	rc = join_text(message, &text, err);
	if (rc != TAU_OK) {
		tau_str_free(&text);
		return rc;
	}
	has_text = text.len != 0;
	if (!has_image) {
		if (!has_text) {
			tau_str_free(&text);
			return TAU_OK;
		}
		message_obj = yyjson_mut_obj(doc);
		if (message_obj == NULL) {
			tau_str_free(&text);
			tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory");
			return TAU_ERR_NOMEM;
		}
		yyjson_mut_obj_add_strcpy(doc, message_obj, "role", "user");
		yyjson_mut_obj_add_strcpy(doc, message_obj, "content", tau_str_cstr(&text));
		yyjson_mut_arr_append(messages, message_obj);
		tau_str_free(&text);
		return TAU_OK;
	}

	message_obj = yyjson_mut_obj(doc);
	content_array = yyjson_mut_arr(doc);
	if (message_obj == NULL || content_array == NULL) {
		tau_str_free(&text);
		tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_obj_add_strcpy(doc, message_obj, "role", "user");
	for (i = 0; i < message->content_len; i++) {
		const tau_ai_content *content = &message->content[i];
		if (content->type == TAU_AI_CONTENT_TEXT && content->text != NULL) {
			yyjson_mut_val *part = yyjson_mut_obj(doc);
			if (part == NULL) {
				tau_str_free(&text);
				tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory");
				return TAU_ERR_NOMEM;
			}
			yyjson_mut_obj_add_strcpy(doc, part, "type", "text");
			yyjson_mut_obj_add_strcpy(doc, part, "text", content->text);
			yyjson_mut_arr_append(content_array, part);
		} else if (content->type == TAU_AI_CONTENT_IMAGE) {
			tau_str url;
			yyjson_mut_val *part;
			yyjson_mut_val *image;
			tau_str_init(&url);
			rc = build_image_url(content, &url, err);
			if (rc != TAU_OK) {
				tau_str_free(&url);
				tau_str_free(&text);
				return rc;
			}
			part = yyjson_mut_obj(doc);
			image = yyjson_mut_obj(doc);
			if (part == NULL || image == NULL) {
				tau_str_free(&url);
				tau_str_free(&text);
				tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory");
				return TAU_ERR_NOMEM;
			}
			yyjson_mut_obj_add_strcpy(doc, part, "type", "image_url");
			yyjson_mut_obj_add_strcpy(doc, image, "url", tau_str_cstr(&url));
			yyjson_mut_obj_add_val(doc, part, "image_url", image);
			yyjson_mut_arr_append(content_array, part);
			tau_str_free(&url);
		}
	}
	if (yyjson_mut_arr_size(content_array) == 0) {
		tau_str_free(&text);
		return TAU_OK;
	}
	yyjson_mut_obj_add_val(doc, message_obj, "content", content_array);
	yyjson_mut_arr_append(messages, message_obj);
	tau_str_free(&text);
	return TAU_OK;
}

static int append_assistant_message(yyjson_mut_doc *doc, yyjson_mut_val *messages,
									const tau_ai_message *message, tau_err *err) {
	tau_str text;
	yyjson_mut_val *message_obj;
	yyjson_mut_val *tool_calls = NULL;
	size_t i;
	int rc;

	tau_str_init(&text);
	rc = join_text(message, &text, err);
	if (rc != TAU_OK) {
		tau_str_free(&text);
		return rc;
	}
	for (i = 0; i < message->content_len; i++) {
		if (message->content[i].type == TAU_AI_CONTENT_TOOL_CALL) {
			if (tool_calls == NULL) {
				tool_calls = yyjson_mut_arr(doc);
				if (tool_calls == NULL) {
					tau_str_free(&text);
					tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory");
					return TAU_ERR_NOMEM;
				}
			}
			{
				const tau_ai_content *content = &message->content[i];
				yyjson_mut_val *call = yyjson_mut_obj(doc);
				yyjson_mut_val *function = yyjson_mut_obj(doc);
				if (call == NULL || function == NULL) {
					tau_str_free(&text);
					tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory");
					return TAU_ERR_NOMEM;
				}
				yyjson_mut_obj_add_strcpy(doc, call, "id",
										 content->tool_call_id != NULL ? content->tool_call_id : "");
				yyjson_mut_obj_add_strcpy(doc, call, "type", "function");
				yyjson_mut_obj_add_strcpy(doc, function, "name",
										 content->tool_name != NULL ? content->tool_name : "");
				yyjson_mut_obj_add_strcpy(doc, function, "arguments",
										 content->arguments_json != NULL
											 ? content->arguments_json
											 : "{}");
				yyjson_mut_obj_add_val(doc, call, "function", function);
				yyjson_mut_arr_append(tool_calls, call);
			}
		}
	}
	if (text.len == 0 && tool_calls == NULL) {
		tau_str_free(&text);
		return TAU_OK;
	}
	message_obj = yyjson_mut_obj(doc);
	if (message_obj == NULL) {
		tau_str_free(&text);
		tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_obj_add_strcpy(doc, message_obj, "role", "assistant");
	yyjson_mut_obj_add_strcpy(doc, message_obj, "content", tau_str_cstr(&text));
	if (tool_calls != NULL) {
		yyjson_mut_obj_add_val(doc, message_obj, "tool_calls", tool_calls);
	}
	yyjson_mut_arr_append(messages, message_obj);
	tau_str_free(&text);
	return TAU_OK;
}

static int append_tool_result_messages(yyjson_mut_doc *doc, yyjson_mut_val *messages,
									   const tau_ai_message *message, tau_err *err) {
	size_t i;

	for (i = 0; i < message->content_len; i++) {
		const tau_ai_content *content = &message->content[i];
		yyjson_mut_val *message_obj;
		if (content->type != TAU_AI_CONTENT_TOOL_RESULT) {
			continue;
		}
		message_obj = yyjson_mut_obj(doc);
		if (message_obj == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory");
			return TAU_ERR_NOMEM;
		}
		yyjson_mut_obj_add_strcpy(doc, message_obj, "role", "tool");
		yyjson_mut_obj_add_strcpy(doc, message_obj, "tool_call_id",
								  content->tool_call_id != NULL ? content->tool_call_id : "");
		if (content->part_len != 0) {
			yyjson_mut_val *parts = yyjson_mut_arr(doc);
			size_t j;

			if (parts == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory");
				return TAU_ERR_NOMEM;
			}
			for (j = 0; j < content->part_len; j++) {
				const tau_ai_content *part = &content->parts[j];

				if (part->type == TAU_AI_CONTENT_TEXT) {
					yyjson_mut_val *text = yyjson_mut_obj(doc);

					if (text == NULL) {
						tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory");
						return TAU_ERR_NOMEM;
					}
					yyjson_mut_obj_add_strcpy(doc, text, "type", "text");
					yyjson_mut_obj_add_strcpy(doc, text, "text",
											  part->text != NULL ? part->text : "");
					yyjson_mut_arr_append(parts, text);
				} else if (part->type == TAU_AI_CONTENT_IMAGE) {
					tau_str url;
					yyjson_mut_val *image;
					yyjson_mut_val *wrapper;
					int rc;

					tau_str_init(&url);
					rc = build_image_url(part, &url, err);
					if (rc != TAU_OK) {
						tau_str_free(&url);
						return rc;
					}
					image = yyjson_mut_obj(doc);
					wrapper = yyjson_mut_obj(doc);
					if (image == NULL || wrapper == NULL) {
						tau_str_free(&url);
						tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory");
						return TAU_ERR_NOMEM;
					}
					yyjson_mut_obj_add_strcpy(doc, image, "type", "image_url");
					yyjson_mut_obj_add_strcpy(doc, wrapper, "url", tau_str_cstr(&url));
					yyjson_mut_obj_add_val(doc, image, "image_url", wrapper);
					yyjson_mut_arr_append(parts, image);
					tau_str_free(&url);
				}
			}
			yyjson_mut_obj_add_val(doc, message_obj, "content", parts);
		} else {
			yyjson_mut_obj_add_strcpy(doc, message_obj, "content",
									  content->text != NULL ? content->text : "");
		}
		yyjson_mut_arr_append(messages, message_obj);
	}
	return TAU_OK;
}

static yyjson_mut_val *copy_schema(yyjson_mut_doc *doc, const char *json, tau_err *err) {
	yyjson_doc *parsed;
	yyjson_val *root;
	yyjson_mut_val *copy;

	if (json == NULL || json[0] == '\0') {
		return yyjson_mut_obj(doc);
	}
	parsed = read_json(json, strlen(json));
	if (parsed == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "openai", "invalid tool parameters JSON");
		return NULL;
	}
	root = yyjson_doc_get_root(parsed);
	if (root == NULL || !yyjson_is_obj(root)) {
		tau_err_set(err, TAU_ERR_INVALID, "openai", "tool parameters must be an object");
		yyjson_doc_free(parsed);
		return NULL;
	}
	copy = yyjson_val_mut_copy(doc, root);
	yyjson_doc_free(parsed);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory copying tool parameters");
	}
	return copy;
}

static const char *reasoning_effort(const char *level) {
	if (level == NULL || level[0] == '\0' || strcmp(level, "off") == 0) {
		return NULL;
	}
	if (strcmp(level, "xhigh") == 0 || strcmp(level, "max") == 0) {
		return "high";
	}
	if (strcmp(level, "minimal") == 0 || strcmp(level, "low") == 0 ||
		strcmp(level, "medium") == 0 || strcmp(level, "high") == 0) {
		return level;
	}
	return NULL;
}

static int build_request(const tau_ai_openai_options *options, tau_str *out, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *messages;
	yyjson_mut_val *stream_options;
	yyjson_mut_val *tools;
	tau_str system;
	const char *effort;
	char *text;
	size_t len = 0;
	size_t i;
	int rc = TAU_OK;

	doc = yyjson_mut_doc_new(NULL);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory building request");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	messages = yyjson_mut_arr(doc);
	if (root == NULL || messages == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory building request");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	yyjson_mut_obj_add_strcpy(doc, root, "model", options->model);
	yyjson_mut_obj_add_uint(doc, root, "max_tokens",
							options->max_tokens != 0 ? options->max_tokens : OPENAI_DEFAULT_MAX_TOKENS);
	yyjson_mut_obj_add_bool(doc, root, "stream", true);
	if (options->has_temperature) {
		yyjson_mut_obj_add_real(doc, root, "temperature", options->temperature);
	}
	effort = reasoning_effort(options->thinking_level);
	if (effort != NULL) {
		yyjson_mut_obj_add_strcpy(doc, root, "reasoning_effort", effort);
	}
	/* Keyless endpoints are local servers (Ollama, llama.cpp, ...); the
	 * include_usage extension is optional there and some strict servers
	 * reject unknown request fields. */
	if (options->api_key[0] != '\0') {
		stream_options = yyjson_mut_obj(doc);
		if (stream_options != NULL) {
			yyjson_mut_obj_add_bool(doc, stream_options, "include_usage", true);
			yyjson_mut_obj_add_val(doc, root, "stream_options", stream_options);
		}
	}

	tau_str_init(&system);
	if (options->system_prompt != NULL && tau_str_append_cstr(&system, options->system_prompt, err) != TAU_OK) {
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		tau_str_free(&system);
		yyjson_mut_doc_free(doc);
		return rc;
	}
	for (i = 0; i < options->message_len; i++) {
		if (options->messages[i].role == TAU_AI_ROLE_SYSTEM) {
			if (system.len != 0 && tau_str_append_cstr(&system, "\n\n", err) != TAU_OK) {
				rc = err != NULL ? err->code : TAU_ERR_NOMEM;
				tau_str_free(&system);
				yyjson_mut_doc_free(doc);
				return rc;
			}
			if (join_text(&options->messages[i], &system, err) != TAU_OK) {
				rc = err != NULL ? err->code : TAU_ERR_NOMEM;
				tau_str_free(&system);
				yyjson_mut_doc_free(doc);
				return rc;
			}
		}
	}
	if (system.len != 0) {
		rc = append_system_message(doc, messages, tau_str_cstr(&system), err);
		tau_str_free(&system);
		if (rc != TAU_OK) {
			yyjson_mut_doc_free(doc);
			return rc;
		}
	} else {
		tau_str_free(&system);
	}

	for (i = 0; i < options->message_len; i++) {
		const tau_ai_message *message = &options->messages[i];

		/* An incomplete turn must not be replayed: partial tool calls and
		 * thinking would be rejected by the provider on the next turn. */
		if (message->role == TAU_AI_ROLE_ASSISTANT &&
			(message->stop_reason == TAU_AI_STOP_ERROR ||
			 message->stop_reason == TAU_AI_STOP_ABORTED)) {
			continue;
		}
		switch (message->role) {
		case TAU_AI_ROLE_SYSTEM:
			break;
		case TAU_AI_ROLE_USER:
			rc = append_user_message(doc, messages, message, err);
			break;
		case TAU_AI_ROLE_ASSISTANT:
			rc = append_assistant_message(doc, messages, message, err);
			break;
		case TAU_AI_ROLE_TOOL_RESULT:
			rc = append_tool_result_messages(doc, messages, message, err);
			break;
		}
		if (rc != TAU_OK) {
			yyjson_mut_doc_free(doc);
			return rc;
		}
	}
	if (yyjson_mut_arr_size(messages) == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "openai", "request has no messages");
		yyjson_mut_doc_free(doc);
		return TAU_ERR_INVALID;
	}
	yyjson_mut_obj_add_val(doc, root, "messages", messages);
	if (options->tool_len != 0) {
		tools = yyjson_mut_arr(doc);
		if (tools == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory building tools");
			yyjson_mut_doc_free(doc);
			return TAU_ERR_NOMEM;
		}
		for (i = 0; i < options->tool_len; i++) {
			const tau_ai_tool *tool = &options->tools[i];
			yyjson_mut_val *tool_obj = yyjson_mut_obj(doc);
			yyjson_mut_val *function = yyjson_mut_obj(doc);
			yyjson_mut_val *schema = copy_schema(doc, tool->parameters_json, err);
			if (tool_obj == NULL || function == NULL || schema == NULL) {
				if (err != NULL && err->code == TAU_OK) {
					tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory building tools");
				}
				yyjson_mut_doc_free(doc);
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			yyjson_mut_obj_add_strcpy(doc, tool_obj, "type", "function");
			yyjson_mut_obj_add_strcpy(doc, function, "name",
									  tool->name != NULL ? tool->name : "");
			if (tool->description != NULL) {
				yyjson_mut_obj_add_strcpy(doc, function, "description", tool->description);
			}
			yyjson_mut_obj_add_val(doc, function, "parameters", schema);
			yyjson_mut_obj_add_val(doc, tool_obj, "function", function);
			yyjson_mut_arr_append(tools, tool_obj);
		}
		yyjson_mut_obj_add_val(doc, root, "tools", tools);
	}
	text = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &len);
	if (text == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "openai", "failed to serialize request");
		yyjson_mut_doc_free(doc);
		return TAU_ERR_JSON;
	}
	rc = tau_str_set(out, text, len, err);
	free(text);
	yyjson_mut_doc_free(doc);
	return rc;
}

static char *build_url(const char *base_url) {
	const char *base = base_url != NULL ? base_url : OPENAI_DEFAULT_BASE_URL;
	size_t len = strlen(base);
	bool trailing_slash = len != 0 && base[len - 1] == '/';
	const char *suffix = trailing_slash ? "chat/completions" : "/chat/completions";
	size_t suffix_len = strlen(suffix);
	char *url;

	if (len >= 17 && strcmp(base + len - 17, "/chat/completions") == 0) {
		url = (char *)malloc(len + 1);
		if (url != NULL) {
			memcpy(url, base, len + 1);
		}
		return url;
	}
	url = (char *)malloc(len + suffix_len + 1);
	if (url == NULL) {
		return NULL;
	}
	memcpy(url, base, len);
	memcpy(url + len, suffix, suffix_len + 1);
	return url;
}

typedef struct {
	tau_err_code result;
	tau_err error;
	tau_ai_retry_headers retry_headers;
	tau_ai_message message;
	long status;
	bool started;
} openai_attempt_result;

static int openai_attempt(const tau_ai_openai_options *options, const char *url,
						  const char *const *headers, const tau_str *body,
						  openai_attempt_result *out, tau_err *err) {
	openai_stream stream;
	tau_http_request request;
	tau_http_callbacks callbacks;
	tau_sse_callbacks sse_callbacks;
	bool sched_initialized = false;
	bool http_initialized = false;
	bool sse_initialized = false;
	int rc = TAU_OK;

	memset(out, 0, sizeof(*out));
	tau_err_clear(&out->error);
	memset(&stream, 0, sizeof(stream));
	stream.cb = options->on_event;
	stream.userdata = options->ctx;
	stream.should_abort = options->should_abort;
	stream.abort_ctx = options->abort_ctx;
	stream.result = TAU_OK;
	tau_str_init(&stream.raw_body);
	tau_ai_message_init(&stream.message, TAU_AI_ROLE_ASSISTANT, (int64_t)tau_wall_ms());
	if (tau_ai_message_set_meta(&stream.message, "openai", options->model, err) != TAU_OK) {
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		goto cleanup;
	}
	if (tau_sched_init(&stream.sched, err) != TAU_OK) {
		rc = err != NULL ? err->code : TAU_ERR_STATE;
		goto cleanup;
	}
	sched_initialized = true;
	stream.sched_ready = true;
	if (check_abort(&stream)) {
		rc = TAU_ERR_CANCELED;
		goto cleanup;
	}
	if (tau_http_init(&stream.http, &stream.sched, err) != TAU_OK) {
		rc = err != NULL ? err->code : TAU_ERR_STATE;
		goto cleanup;
	}
	http_initialized = true;
	memset(&sse_callbacks, 0, sizeof(sse_callbacks));
	sse_callbacks.on_event = on_sse_event;
	if (tau_sse_init(&stream.sse, &sse_callbacks, &stream, TAU_SSE_DEFAULT_MAX_LINE,
					 TAU_SSE_DEFAULT_MAX_EVENT, err) != TAU_OK) {
		rc = err != NULL ? err->code : TAU_ERR_STATE;
		goto cleanup;
	}
	sse_initialized = true;
	memset(&callbacks, 0, sizeof(callbacks));
	callbacks.on_headers = on_headers;
	callbacks.on_body = on_body;
	callbacks.on_complete = on_complete;
	memset(&request, 0, sizeof(request));
	request.method = "POST";
	request.url = url;
	request.headers = headers;
	request.body = body->data;
	request.body_len = body->len;
	request.connect_timeout_ms = 10000;
	request.total_timeout_ms = options->timeout_ms != 0 ? (long)options->timeout_ms
													   : (long)OPENAI_DEFAULT_TIMEOUT_MS;
	request.follow_redirects = false;
	request.user_agent = "tau/0.1.0";
	stream.handle = tau_http_start(&stream.http, &request, &callbacks, &stream, err);
	if (stream.handle == NULL) {
		rc = err != NULL ? err->code : TAU_ERR_STATE;
		goto cleanup;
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
	if (stream.result != TAU_OK) {
		rc = stream.result;
	}

cleanup:
	if (stream.handle != NULL) {
		tau_http_handle_free(stream.handle);
	}
	if (sse_initialized) {
		tau_sse_free(&stream.sse);
	}
	if (http_initialized) {
		tau_http_free(&stream.http);
	}
	if (sched_initialized) {
		tau_sched_free(&stream.sched);
	}
	tau_str_free(&stream.raw_body);
	out->message = stream.message;
	memset(&stream.message, 0, sizeof(stream.message));
	out->result = rc;
	out->status = stream.status;
	out->started = stream.started;
	out->retry_headers = stream.retry_headers;
	out->error = stream.last_error;
	if (rc != TAU_OK && out->error.code == TAU_OK && err != NULL) {
		out->error = *err;
	}
	return rc;
}

int tau_ai_openai_stream(const tau_ai_openai_options *options, tau_err *err) {
	tau_str body;
	char auth_header[1152];
	const char *headers[5];
	char *url = NULL;
	unsigned attempt;
	int header_len;
	int rc = TAU_OK;

	if (options == NULL || options->model == NULL || options->api_key == NULL ||
		options->on_event == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "openai", "missing model, callback, or API key");
		return TAU_ERR_INVALID;
	}
	if (options->message_len != 0 && options->messages == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "openai", "null message array");
		return TAU_ERR_INVALID;
	}
	tau_str_init(&body);
	rc = build_request(options, &body, err);
	if (rc != TAU_OK) {
		tau_str_free(&body);
		return rc;
	}
	url = build_url(options->base_url);
	if (url == NULL) {
		tau_str_free(&body);
		tau_err_set(err, TAU_ERR_NOMEM, "openai", "out of memory building URL");
		return TAU_ERR_NOMEM;
	}
	headers[0] = "content-type: application/json";
	headers[1] = "accept: text/event-stream";
	headers[2] = NULL;
	if (options->api_key[0] != '\0') {
		header_len = snprintf(auth_header, sizeof(auth_header),
							  "Authorization: Bearer %s", options->api_key);
		if (header_len < 0 || header_len >= (int)sizeof(auth_header)) {
			free(url);
			tau_str_free(&body);
			tau_err_set(err, TAU_ERR_INVALID, "openai", "API key header is too long");
			return TAU_ERR_INVALID;
		}
		headers[2] = auth_header;
	}
	headers[3] = NULL;

	for (attempt = 0;; attempt++) {
		openai_attempt_result result;
		tau_err delay_err;
		uint32_t delay_ms = 0;
		bool retryable = false;

		rc = openai_attempt(options, url, headers, &body, &result, err);
		if (rc == TAU_OK) {
			tau_ai_message_free(&result.message);
			break;
		}
		if (attempt >= options->max_retries || result.started) {
			notify_error(&result.message, &result.error, options->on_event, options->ctx);
			tau_ai_message_free(&result.message);
			break;
		}
		if (result.status >= 400) {
			retryable = tau_ai_retry_allowed(result.status, &result.retry_headers);
		} else if (result.status == 0 &&
				   (rc == TAU_ERR_IO || rc == TAU_ERR_TIMEOUT)) {
			retryable = true;
		}
		if (!retryable) {
			notify_error(&result.message, &result.error, options->on_event, options->ctx);
			tau_ai_message_free(&result.message);
			break;
		}
		tau_err_clear(&delay_err);
		if (tau_ai_retry_delay_ms(&result.retry_headers, attempt, options->max_retry_delay_ms,
								  &delay_ms, &delay_err) != TAU_OK) {
			tau_err_set(err, delay_err.code, "openai", "%s. %s", delay_err.message,
						result.error.message[0] != '\0' ? result.error.message : "provider error");
			notify_error(&result.message, &result.error, options->on_event, options->ctx);
			tau_ai_message_free(&result.message);
			rc = delay_err.code;
			break;
		}
		tau_ai_message_free(&result.message);
		if (delay_ms != 0) {
			tau_sleep_ms(delay_ms);
		}
	}
	free(url);
	tau_str_free(&body);
	return rc;
}
