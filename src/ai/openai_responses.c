#include "ai/openai_responses.h"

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

#define RESPONSES_DEFAULT_BASE_URL "https://api.openai.com/v1"
#define RESPONSES_DEFAULT_MAX_TOKENS 1024u
#define RESPONSES_DEFAULT_TIMEOUT_MS 120000u
#define RESPONSES_MIN_OUTPUT_TOKENS 16u
#define RESPONSES_MAX_OUTPUT_SLOTS 32u

typedef struct {
	tau_ai_content_type type;
	size_t index;
	bool open;
} responses_slot;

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
	responses_slot slots[RESPONSES_MAX_OUTPUT_SLOTS];
	bool sched_ready;
	bool finished;
	bool started;
	bool terminal;
} responses_stream;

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

#define RESPONSES_MAX_ID 160u

/*
 * OpenCode-style providers use ``call_id`` for tool results, but stateless
 * Responses replay also needs the ``fc_*`` output item id. tau stores both in
 * the tool call id as ``call_id|fc_id`` (the same encoding pi uses) and splits
 * them again when building the request.
 */
static void split_tool_id(const char *composite, char *call_id, size_t call_cap,
						  char *item_id, size_t item_cap) {
	const char *separator;
	size_t len;

	if (call_id != NULL && call_cap != 0) {
		call_id[0] = '\0';
	}
	if (item_id != NULL && item_cap != 0) {
		item_id[0] = '\0';
	}
	if (composite == NULL) {
		return;
	}
	separator = strchr(composite, '|');
	if (separator == NULL) {
		if (call_id != NULL && call_cap != 0) {
			(void)snprintf(call_id, call_cap, "%s", composite);
		}
		return;
	}
	if (call_id != NULL && call_cap != 0) {
		len = (size_t)(separator - composite);
		if (len >= call_cap) {
			len = call_cap - 1;
		}
		memcpy(call_id, composite, len);
		call_id[len] = '\0';
	}
	if (item_id != NULL && item_cap != 0) {
		(void)snprintf(item_id, item_cap, "%s", separator + 1);
	}
}

static void build_tool_id(char *out, size_t cap, const char *call_id, const char *item_id) {
	if (out == NULL || cap == 0) {
		return;
	}
	if (call_id != NULL && item_id != NULL && call_id[0] != '\0' && item_id[0] != '\0') {
		(void)snprintf(out, cap, "%s|%s", call_id, item_id);
	} else {
		(void)snprintf(out, cap, "%s", call_id != NULL ? call_id : "");
	}
}

static bool tool_id_is_pairable(const char *composite) {
	const char *separator = composite != NULL ? strchr(composite, '|') : NULL;

	return separator != NULL && strncmp(separator + 1, "fc_", 3) == 0;
}

/* Same rule as pi: the reasoning item needs the id and the encrypted payload,
 * otherwise replaying it statelessly is rejected by the API. */
static bool reasoning_is_replayable(const char *signature) {
	yyjson_doc *doc;
	yyjson_val *root;
	const char *type;
	const char *id;
	const char *encrypted;
	bool replayable;

	if (signature == NULL) {
		return false;
	}
	doc = read_json(signature, strlen(signature));
	if (doc == NULL) {
		return false;
	}
	root = yyjson_doc_get_root(doc);
	type = val_str(root, "type");
	id = val_str(root, "id");
	encrypted = val_str(root, "encrypted_content");
	replayable = type != NULL && strcmp(type, "reasoning") == 0 && id != NULL &&
				 id[0] != '\0' && encrypted != NULL && encrypted[0] != '\0';
	yyjson_doc_free(doc);
	return replayable;
}

static char *serialize_json_value(const yyjson_val *value) {
	size_t len = 0;

	return yyjson_val_write(value, YYJSON_WRITE_NOFLAG, &len);
}

static bool append_bytes(char **slot, size_t *len, const char *data, size_t add, tau_err *err) {
	char *next;
	size_t total;

	if (add == 0) {
		return true;
	}
	if (*len > ((size_t)-1) - add - 1) {
		tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "content is too large");
		return false;
	}
	total = *len + add;
	next = (char *)realloc(*slot, total + 1);
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory growing content");
		return false;
	}
	memcpy(next + *len, data, add);
	next[total] = '\0';
	*slot = next;
	*len = total;
	return true;
}

static void emit_simple(responses_stream *stream, tau_ai_event_type type, size_t index,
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

static void ensure_started(responses_stream *stream) {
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

static void close_slot(responses_stream *stream, size_t output_index) {
	responses_slot *slot;
	tau_ai_content *content;

	if (output_index >= RESPONSES_MAX_OUTPUT_SLOTS) {
		return;
	}
	slot = &stream->slots[output_index];
	if (!slot->open) {
		return;
	}
	content = &stream->message.content[slot->index];
	if (slot->type == TAU_AI_CONTENT_TEXT) {
		emit_simple(stream, TAU_AI_EVENT_TEXT_END, slot->index, content->text,
					content->text_len, NULL);
	} else if (slot->type == TAU_AI_CONTENT_THINKING) {
		emit_simple(stream, TAU_AI_EVENT_THINKING_END, slot->index, content->text,
					content->text_len, NULL);
	} else if (slot->type == TAU_AI_CONTENT_TOOL_CALL) {
		if (content->arguments_json == NULL || content->arguments_json[0] == '\0') {
			(void)tau_ai_content_set_tool_call(content, content->tool_call_id,
											   content->tool_name, "{}", NULL);
		}
		emit_simple(stream, TAU_AI_EVENT_TOOLCALL_END, slot->index, NULL, 0, content);
	}
	slot->open = false;
}

static void emit_done(responses_stream *stream) {
	tau_ai_event event;
	size_t i;

	if (stream->finished) {
		return;
	}
	ensure_started(stream);
	for (i = 0; i < RESPONSES_MAX_OUTPUT_SLOTS; i++) {
		close_slot(stream, i);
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

static void emit_error(responses_stream *stream, tau_err_code code, const char *message) {
	if (stream->finished) {
		return;
	}
	(void)tau_ai_message_set_error(&stream->message, message, NULL);
	stream->message.stop_reason = TAU_AI_STOP_ERROR;
	tau_err_set(&stream->last_error, code, "openai-responses", "%s",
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

static bool check_abort(responses_stream *stream) {
	if (stream->finished || stream->should_abort == NULL ||
		!stream->should_abort(stream->abort_ctx)) {
		return false;
	}
	emit_error(stream, TAU_ERR_CANCELED, "Operation aborted");
	return true;
}

static tau_ai_content *append_content(responses_stream *stream, tau_ai_content_type type,
									  size_t *index, tau_err *err) {
	tau_ai_content *content = tau_ai_message_add(&stream->message, type, err);

	if (content == NULL) {
		return NULL;
	}
	*index = stream->message.content_len - 1;
	return content;
}

static responses_slot *open_slot(responses_stream *stream, size_t output_index,
								 tau_ai_content_type type, const char *id, const char *name) {
	responses_slot *slot;
	tau_ai_content *content;

	if (output_index >= RESPONSES_MAX_OUTPUT_SLOTS) {
		emit_error(stream, TAU_ERR_PROVIDER, "too many output items");
		return NULL;
	}
	slot = &stream->slots[output_index];
	if (slot->open) {
		return slot->type == type ? slot : NULL;
	}
	ensure_started(stream);
	content = append_content(stream, type, &slot->index, NULL);
	if (content == NULL) {
		emit_error(stream, TAU_ERR_NOMEM, "out of memory");
		return NULL;
	}
	if (type == TAU_AI_CONTENT_TEXT) {
		(void)tau_ai_content_set_text(content, "", 0, NULL);
		emit_simple(stream, TAU_AI_EVENT_TEXT_START, slot->index, content->text, 0, NULL);
	} else if (type == TAU_AI_CONTENT_THINKING) {
		(void)tau_ai_content_set_thinking(content, "", 0, NULL, NULL);
		emit_simple(stream, TAU_AI_EVENT_THINKING_START, slot->index, content->text, 0, NULL);
	} else {
		if (tau_ai_content_set_tool_call(content, id != NULL ? id : "",
										 name != NULL ? name : "", "", NULL) != TAU_OK) {
			emit_error(stream, TAU_ERR_NOMEM, "out of memory");
			return NULL;
		}
		emit_simple(stream, TAU_AI_EVENT_TOOLCALL_START, slot->index, NULL, 0, content);
	}
	slot->type = type;
	slot->open = true;
	return slot;
}

static void append_text_slot(responses_stream *stream, size_t output_index, const char *delta,
							 tau_ai_content_type type) {
	responses_slot *slot;
	tau_ai_content *content;
	tau_err append_err;

	if (delta == NULL || delta[0] == '\0') {
		return;
	}
	slot = open_slot(stream, output_index, type, NULL, NULL);
	if (slot == NULL) {
		return;
	}
	content = &stream->message.content[slot->index];
	tau_err_clear(&append_err);
	if (!append_bytes(&content->text, &content->text_len, delta, strlen(delta), &append_err)) {
		emit_error(stream, append_err.code, append_err.message);
		return;
	}
	emit_simple(stream,
				type == TAU_AI_CONTENT_THINKING ? TAU_AI_EVENT_THINKING_DELTA
												: TAU_AI_EVENT_TEXT_DELTA,
				slot->index, delta, strlen(delta), NULL);
}

static void append_tool_delta(responses_stream *stream, size_t output_index, const char *delta) {
	responses_slot *slot;
	tau_ai_content *content;
	tau_err append_err;

	if (delta == NULL || delta[0] == '\0') {
		return;
	}
	slot = open_slot(stream, output_index, TAU_AI_CONTENT_TOOL_CALL, "", "");
	if (slot == NULL) {
		return;
	}
	content = &stream->message.content[slot->index];
	tau_err_clear(&append_err);
	if (!append_bytes(&content->arguments_json, &content->text_len, delta, strlen(delta),
					  &append_err)) {
		emit_error(stream, append_err.code, append_err.message);
		return;
	}
	emit_simple(stream, TAU_AI_EVENT_TOOLCALL_DELTA, slot->index, delta, strlen(delta), content);
}

static void handle_item_added(responses_stream *stream, yyjson_val *root) {
	yyjson_val *item = obj_get(root, "item");
	const char *type;
	uint64_t output_index = 0;

	if (item == NULL || !yyjson_is_obj(item)) {
		return;
	}
	(void)val_u64(root, "output_index", &output_index);
	type = val_str(item, "type");
	if (type == NULL) {
		return;
	}
	if (strcmp(type, "reasoning") == 0) {
		(void)open_slot(stream, (size_t)output_index, TAU_AI_CONTENT_THINKING, NULL, NULL);
	} else if (strcmp(type, "message") == 0) {
		(void)open_slot(stream, (size_t)output_index, TAU_AI_CONTENT_TEXT, NULL, NULL);
	} else if (strcmp(type, "function_call") == 0) {
		char tool_id[RESPONSES_MAX_ID];

		build_tool_id(tool_id, sizeof(tool_id), val_str(item, "call_id"),
					  val_str(item, "id"));
		(void)open_slot(stream, (size_t)output_index, TAU_AI_CONTENT_TOOL_CALL, tool_id,
						val_str(item, "name"));
	}
}

static void join_item_text(yyjson_val *items, tau_str *out) {
	size_t i;
	size_t count;

	if (items == NULL || !yyjson_is_arr(items)) {
		return;
	}
	count = yyjson_arr_size(items);
	for (i = 0; i < count; i++) {
		yyjson_val *item = yyjson_arr_get(items, i);
		const char *text = val_str(item, "text");

		if (text == NULL) {
			text = val_str(item, "refusal");
		}
		if (text == NULL || text[0] == '\0') {
			continue;
		}
		if (out->len != 0) {
			(void)tau_str_append_cstr(out, "\n\n", NULL);
		}
		(void)tau_str_append_cstr(out, text, NULL);
	}
}

static void handle_item_done(responses_stream *stream, yyjson_val *root) {
	yyjson_val *item = obj_get(root, "item");
	const char *type;
	uint64_t output_index = 0;
	responses_slot *slot;
	tau_ai_content *content;

	if (item == NULL || !yyjson_is_obj(item)) {
		return;
	}
	(void)val_u64(root, "output_index", &output_index);
	type = val_str(item, "type");
	if (type == NULL) {
		return;
	}
	if (strcmp(type, "reasoning") == 0) {
		tau_str text;

		slot = open_slot(stream, (size_t)output_index, TAU_AI_CONTENT_THINKING, NULL, NULL);
		if (slot == NULL) {
			return;
		}
		tau_str_init(&text);
		join_item_text(obj_get(item, "summary"), &text);
		if (text.len == 0) {
			join_item_text(obj_get(item, "content"), &text);
		}
		content = &stream->message.content[slot->index];
		{
			/* Keep the streamed deltas when the done item carries no summary. */
			const char *final_text = text.len != 0 ? tau_str_cstr(&text)
												   : (content->text != NULL ? content->text : "");
			size_t final_len = text.len != 0 ? text.len : content->text_len;
			char *signature = serialize_json_value(item);

			(void)tau_ai_content_set_thinking(content, final_text, final_len, signature,
											  NULL);
			free(signature);
		}
		tau_str_free(&text);
		close_slot(stream, (size_t)output_index);
	} else if (strcmp(type, "message") == 0) {
		tau_str text;

		slot = open_slot(stream, (size_t)output_index, TAU_AI_CONTENT_TEXT, NULL, NULL);
		if (slot == NULL) {
			return;
		}
		tau_str_init(&text);
		join_item_text(obj_get(item, "content"), &text);
		content = &stream->message.content[slot->index];
		if (text.len != 0) {
			(void)tau_ai_content_set_text(content, tau_str_cstr(&text), text.len, NULL);
		}
		tau_str_free(&text);
		close_slot(stream, (size_t)output_index);
	} else if (strcmp(type, "function_call") == 0) {
		const char *arguments = val_str(item, "arguments");
		const char *call_id = val_str(item, "call_id");
		const char *item_id = val_str(item, "id");
		const char *existing = NULL;
		char existing_call[RESPONSES_MAX_ID];
		char existing_item[RESPONSES_MAX_ID];
		char tool_id[RESPONSES_MAX_ID];

		if (output_index < RESPONSES_MAX_OUTPUT_SLOTS &&
			stream->slots[output_index].open) {
			existing = stream->message.content[stream->slots[output_index].index].tool_call_id;
		}
		split_tool_id(existing, existing_call, sizeof(existing_call), existing_item,
					  sizeof(existing_item));
		build_tool_id(tool_id, sizeof(tool_id),
					  call_id != NULL ? call_id : existing_call,
					  item_id != NULL ? item_id : existing_item);
		slot = open_slot(stream, (size_t)output_index, TAU_AI_CONTENT_TOOL_CALL, tool_id,
						 val_str(item, "name"));
		if (slot == NULL) {
			return;
		}
		content = &stream->message.content[slot->index];
		(void)tau_ai_content_set_tool_call(content, tool_id,
										  val_str(item, "name") != NULL
											  ? val_str(item, "name")
											  : content->tool_name,
										  arguments != NULL ? arguments
															: (content->arguments_json != NULL
																   ? content->arguments_json
																   : "{}"),
										  NULL);
		close_slot(stream, (size_t)output_index);
	}
}

static void handle_arguments_done(responses_stream *stream, yyjson_val *root) {
	const char *arguments = val_str(root, "arguments");
	uint64_t output_index = 0;
	responses_slot *slot;
	tau_ai_content *content;
	size_t previous;

	if (arguments == NULL) {
		return;
	}
	(void)val_u64(root, "output_index", &output_index);
	slot = open_slot(stream, (size_t)output_index, TAU_AI_CONTENT_TOOL_CALL, "", "");
	if (slot == NULL) {
		return;
	}
	content = &stream->message.content[slot->index];
	previous = content->arguments_json != NULL ? strlen(content->arguments_json) : 0;
	if (previous != 0 && strncmp(arguments, content->arguments_json, previous) != 0) {
		previous = 0;
	}
	/* `set_tool_call` duplicates its inputs before freeing, so the old
	 * pointers may be passed back safely. */
	(void)tau_ai_content_set_tool_call(content,
									  content->tool_call_id != NULL ? content->tool_call_id : "",
									  content->tool_name != NULL ? content->tool_name : "",
									  arguments, NULL);
	if (previous < strlen(arguments)) {
		const char *delta = arguments + previous;
		emit_simple(stream, TAU_AI_EVENT_TOOLCALL_DELTA, slot->index, delta, strlen(delta),
					content);
	}
}

static void update_usage(tau_ai_usage *usage, yyjson_val *response) {
	yyjson_val *usage_obj = obj_get(response, "usage");
	yyjson_val *details;
	uint64_t input = 0;
	uint64_t output = 0;
	uint64_t cached = 0;
	uint64_t cache_write = 0;

	if (usage_obj == NULL || !yyjson_is_obj(usage_obj)) {
		return;
	}
	(void)val_u64(usage_obj, "input_tokens", &input);
	(void)val_u64(usage_obj, "output_tokens", &output);
	details = obj_get(usage_obj, "input_tokens_details");
	if (details != NULL && yyjson_is_obj(details)) {
		(void)val_u64(details, "cached_tokens", &cached);
		(void)val_u64(details, "cache_write_tokens", &cache_write);
	}
	usage->cache_read = cached;
	usage->cache_write = cache_write;
	usage->input = input > cached + cache_write ? input - cached - cache_write : 0;
	usage->output = output;
}

static bool has_tool_call(const tau_ai_message *message) {
	size_t i;

	for (i = 0; i < message->content_len; i++) {
		if (message->content[i].type == TAU_AI_CONTENT_TOOL_CALL) {
			return true;
		}
	}
	return false;
}

static void backfill_reasoning_signatures(responses_stream *stream, yyjson_val *response) {
	yyjson_val *output = obj_get(response, "output");
	size_t count;
	size_t i;
	size_t j;

	if (!yyjson_is_arr(output)) {
		return;
	}
	count = yyjson_arr_size(output);
	for (i = 0; i < count; i++) {
		yyjson_val *item = yyjson_arr_get(output, i);
		const char *type = val_str(item, "type");
		const char *id = val_str(item, "id");
		const char *encrypted = val_str(item, "encrypted_content");

		if (type == NULL || strcmp(type, "reasoning") != 0 || id == NULL ||
			encrypted == NULL || encrypted[0] == '\0') {
			continue;
		}
		for (j = 0; j < stream->message.content_len; j++) {
			tau_ai_content *content = &stream->message.content[j];
			yyjson_doc *signature;
			const char *signature_id;

			if (content->type != TAU_AI_CONTENT_THINKING || content->signature == NULL) {
				continue;
			}
			signature = read_json(content->signature, strlen(content->signature));
			if (signature == NULL) {
				continue;
			}
			signature_id = val_str(yyjson_doc_get_root(signature), "id");
			if (signature_id != NULL && strcmp(signature_id, id) == 0) {
				char *updated = serialize_json_value(item);

				if (updated != NULL) {
					free(content->signature);
					content->signature = updated;
				}
				yyjson_doc_free(signature);
				break;
			}
			yyjson_doc_free(signature);
		}
	}
}

static void apply_terminal(responses_stream *stream, yyjson_val *response) {
	const char *id = val_str(response, "id");
	const char *status = val_str(response, "status");
	yyjson_val *details;
	const char *reason = NULL;
	const char *message = NULL;
	yyjson_val *error = obj_get(response, "error");

	if (id != NULL && stream->message.response_id == NULL) {
		(void)tau_ai_message_set_response_id(&stream->message, id, NULL);
	}
	update_usage(&stream->message.usage, response);
	backfill_reasoning_signatures(stream, response);
	stream->terminal = true;

	if (status != NULL && strcmp(status, "failed") == 0) {
		const char *code = val_str(error, "code");
		message = val_str(error, "message");
		if (message == NULL) {
			message = "response failed";
		}
		if (code != NULL && code[0] != '\0') {
			char buffer[256];
			(void)snprintf(buffer, sizeof(buffer), "%s: %s", code, message);
			emit_error(stream, TAU_ERR_PROVIDER, buffer);
		} else {
			emit_error(stream, TAU_ERR_PROVIDER, message);
		}
		return;
	}

	if (status != NULL && strcmp(status, "incomplete") == 0) {
		details = obj_get(response, "incomplete_details");
		reason = val_str(details, "reason");
		if (reason != NULL && strcmp(reason, "max_output_tokens") == 0) {
			stream->message.stop_reason = TAU_AI_STOP_LENGTH;
		} else {
			char buffer[256];
			(void)snprintf(buffer, sizeof(buffer), "Response incomplete: %s",
						   reason != NULL ? reason : "unknown reason");
			emit_error(stream, TAU_ERR_PROVIDER, buffer);
			return;
		}
	} else if (status != NULL &&
			   (strcmp(status, "failed") == 0 || strcmp(status, "cancelled") == 0)) {
		emit_error(stream, TAU_ERR_PROVIDER, "response canceled");
		return;
	} else if (stream->message.stop_reason == TAU_AI_STOP_PENDING) {
		stream->message.stop_reason = TAU_AI_STOP_STOP;
	}

	if (has_tool_call(&stream->message) && stream->message.stop_reason == TAU_AI_STOP_STOP) {
		stream->message.stop_reason = TAU_AI_STOP_TOOL_USE;
	}
	emit_done(stream);
}

static void handle_event(responses_stream *stream, yyjson_val *root) {
	const char *type = val_str(root, "type");
	yyjson_val *response;
	yyjson_val *error;
	const char *message;

	if (type == NULL) {
		error = obj_get(root, "error");
		if (error != NULL) {
			message = val_str(error, "message");
			emit_error(stream, TAU_ERR_PROVIDER, message != NULL ? message : "provider error");
		}
		return;
	}
	if (strcmp(type, "response.created") == 0) {
		response = obj_get(root, "response");
		message = val_str(response, "id");
		if (message != NULL && stream->message.response_id == NULL) {
			(void)tau_ai_message_set_response_id(&stream->message, message, NULL);
		}
	} else if (strcmp(type, "response.output_item.added") == 0) {
		handle_item_added(stream, root);
	} else if (strcmp(type, "response.output_item.done") == 0) {
		handle_item_done(stream, root);
	} else if (strcmp(type, "response.output_text.delta") == 0 ||
			   strcmp(type, "response.refusal.delta") == 0) {
		uint64_t index = 0;

		(void)val_u64(root, "output_index", &index);
		append_text_slot(stream, (size_t)index, val_str(root, "delta"), TAU_AI_CONTENT_TEXT);
	} else if (strcmp(type, "response.reasoning_summary_text.delta") == 0 ||
			   strcmp(type, "response.reasoning_text.delta") == 0) {
		uint64_t index = 0;

		(void)val_u64(root, "output_index", &index);
		append_text_slot(stream, (size_t)index, val_str(root, "delta"), TAU_AI_CONTENT_THINKING);
	} else if (strcmp(type, "response.reasoning_summary_part.done") == 0) {
		uint64_t index = 0;

		(void)val_u64(root, "output_index", &index);
		append_text_slot(stream, (size_t)index, "\n\n", TAU_AI_CONTENT_THINKING);
	} else if (strcmp(type, "response.function_call_arguments.delta") == 0) {
		uint64_t index = 0;

		(void)val_u64(root, "output_index", &index);
		append_tool_delta(stream, (size_t)index, val_str(root, "delta"));
	} else if (strcmp(type, "response.function_call_arguments.done") == 0) {
		handle_arguments_done(stream, root);
	} else if (strcmp(type, "response.completed") == 0 ||
			   strcmp(type, "response.incomplete") == 0) {
		apply_terminal(stream, obj_get(root, "response"));
	} else if (strcmp(type, "response.failed") == 0) {
		const char *code;

		response = obj_get(root, "response");
		stream->terminal = true;
		error = obj_get(response, "error");
		code = val_str(error, "code");
		message = val_str(error, "message");
		if (message == NULL) {
			yyjson_val *details = obj_get(response, "incomplete_details");
			message = val_str(details, "reason");
		}
		if (message == NULL) {
			message = "response failed without details";
		}
		if (code != NULL && code[0] != '\0') {
			char buffer[256];
			(void)snprintf(buffer, sizeof(buffer), "%s: %s", code, message);
			emit_error(stream, TAU_ERR_PROVIDER, buffer);
		} else {
			emit_error(stream, TAU_ERR_PROVIDER, message);
		}
	} else if (strcmp(type, "error") == 0) {
		const char *code = val_str(root, "code");

		message = val_str(root, "message");
		if (message == NULL) {
			message = "provider error";
		}
		if (code != NULL && code[0] != '\0') {
			char buffer[256];
			(void)snprintf(buffer, sizeof(buffer), "%s: %s", code, message);
			emit_error(stream, TAU_ERR_PROVIDER, buffer);
		} else {
			emit_error(stream, TAU_ERR_PROVIDER, message);
		}
	}
}

static void on_sse_event(const char *event, const char *data, size_t data_len, void *ctx) {
	responses_stream *stream = (responses_stream *)ctx;
	yyjson_doc *doc;
	yyjson_val *root;

	(void)event;
	if (check_abort(stream) || stream->finished) {
		return;
	}
	if (data_len == 6 && memcmp(data, "[DONE]", 6) == 0) {
		if (stream->terminal) {
			emit_done(stream);
		} else {
			emit_error(stream, TAU_ERR_PROVIDER,
					   "stream ended before terminal response event");
		}
		return;
	}
	doc = read_json(data, data_len);
	if (doc == NULL) {
		emit_error(stream, TAU_ERR_PROVIDER, "invalid SSE JSON");
		return;
	}
	root = yyjson_doc_get_root(doc);
	handle_event(stream, root);
	yyjson_doc_free(doc);
	(void)check_abort(stream);
}

static void on_body(const char *data, size_t len, void *ctx) {
	responses_stream *stream = (responses_stream *)ctx;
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
	responses_stream *stream = (responses_stream *)ctx;

	tau_ai_retry_headers_capture(&stream->retry_headers, data, len);
}

static void on_complete(long status, const tau_err *err, void *ctx) {
	responses_stream *stream = (responses_stream *)ctx;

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
	if (stream->terminal) {
		emit_done(stream);
		return;
	}
	emit_error(stream, TAU_ERR_PROVIDER, "stream ended before terminal response event");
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
		tau_err_set(err, TAU_ERR_INVALID, "openai-responses", "invalid image content");
		return TAU_ERR_INVALID;
	}
	tau_str_init(&encoded);
	tau_err_clear(&local_err);
	rc = tau_base64_encode(content->data, content->data_len, &encoded, &local_err);
	if (rc != TAU_OK) {
		tau_str_free(&encoded);
		tau_err_set(err, rc, "openai-responses", "%s", local_err.message);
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

static int append_input_user(yyjson_mut_doc *doc, yyjson_mut_val *input,
							 const tau_ai_message *message, tau_err *err) {
	yyjson_mut_val *item;
	yyjson_mut_val *content;
	size_t i;

	item = yyjson_mut_obj(doc);
	if (item == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_obj_add_strcpy(doc, item, "role", "user");
	content = yyjson_mut_arr(doc);
	if (content == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < message->content_len; i++) {
		const tau_ai_content *block = &message->content[i];
		if (block->type == TAU_AI_CONTENT_TEXT && block->text != NULL && block->text_len != 0) {
			yyjson_mut_val *part = yyjson_mut_obj(doc);
			if (part == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
				return TAU_ERR_NOMEM;
			}
			yyjson_mut_obj_add_strcpy(doc, part, "type", "input_text");
			yyjson_mut_obj_add_strcpy(doc, part, "text", block->text);
			yyjson_mut_arr_append(content, part);
		} else if (block->type == TAU_AI_CONTENT_IMAGE) {
			tau_str url;
			yyjson_mut_val *part;
			int rc;

			tau_str_init(&url);
			rc = build_image_url(block, &url, err);
			if (rc != TAU_OK) {
				tau_str_free(&url);
				return rc;
			}
			part = yyjson_mut_obj(doc);
			if (part == NULL) {
				tau_str_free(&url);
				tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
				return TAU_ERR_NOMEM;
			}
			yyjson_mut_obj_add_strcpy(doc, part, "type", "input_image");
			yyjson_mut_obj_add_strcpy(doc, part, "detail", "auto");
			yyjson_mut_obj_add_strcpy(doc, part, "image_url", tau_str_cstr(&url));
			yyjson_mut_arr_append(content, part);
			tau_str_free(&url);
		}
	}
	if (yyjson_mut_arr_size(content) == 0) {
		return TAU_OK;
	}
	yyjson_mut_obj_add_val(doc, item, "content", content);
	yyjson_mut_arr_append(input, item);
	return TAU_OK;
}

static int append_input_assistant(yyjson_mut_doc *doc, yyjson_mut_val *input,
								  const tau_ai_message *message, tau_err *err) {
	bool has_reasoning = false;
	bool all_tool_ids_pairable = true;
	bool replay_reasoning;
	size_t i;

	/*
	 * Reasoning and function-call items must be replayed together: OpenAI
	 * rejects a function_call whose paired rs_* reasoning item is missing. If
	 * any tool call in this turn lacks the `fc_*` half, drop the reasoning
	 * items and omit the function-call ids (the same fallback pi uses for
	 * foreign/mixed histories).
	 */
	for (i = 0; i < message->content_len; i++) {
		const tau_ai_content *block = &message->content[i];

		if (block->type == TAU_AI_CONTENT_THINKING && reasoning_is_replayable(block->signature)) {
			has_reasoning = true;
		} else if (block->type == TAU_AI_CONTENT_TOOL_CALL &&
				   !tool_id_is_pairable(block->tool_call_id)) {
			all_tool_ids_pairable = false;
		}
	}
	replay_reasoning = has_reasoning && all_tool_ids_pairable;

	for (i = 0; i < message->content_len; i++) {
		const tau_ai_content *block = &message->content[i];

		if (block->type == TAU_AI_CONTENT_THINKING) {
			yyjson_doc *signature;
			yyjson_mut_val *copy;

			if (!replay_reasoning || !reasoning_is_replayable(block->signature)) {
				continue;
			}
			signature = read_json(block->signature, strlen(block->signature));
			if (signature == NULL) {
				continue;
			}
			copy = yyjson_val_mut_copy(doc, yyjson_doc_get_root(signature));
			yyjson_doc_free(signature);
			if (copy == NULL || !yyjson_mut_arr_append(input, copy)) {
				tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
				return TAU_ERR_NOMEM;
			}
		} else if (block->type == TAU_AI_CONTENT_TEXT && block->text != NULL &&
				   block->text_len != 0) {
			yyjson_mut_val *item = yyjson_mut_obj(doc);
			yyjson_mut_val *content = yyjson_mut_arr(doc);
			yyjson_mut_val *part = yyjson_mut_obj(doc);
			if (item == NULL || content == NULL || part == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
				return TAU_ERR_NOMEM;
			}
			yyjson_mut_obj_add_strcpy(doc, part, "type", "output_text");
			yyjson_mut_obj_add_strcpy(doc, part, "text", block->text);
			yyjson_mut_obj_add_arr(doc, part, "annotations");
			yyjson_mut_arr_append(content, part);
			yyjson_mut_obj_add_strcpy(doc, item, "type", "message");
			yyjson_mut_obj_add_strcpy(doc, item, "role", "assistant");
			yyjson_mut_obj_add_val(doc, item, "content", content);
			yyjson_mut_arr_append(input, item);
		} else if (block->type == TAU_AI_CONTENT_TOOL_CALL) {
			yyjson_mut_val *item = yyjson_mut_obj(doc);
			char call_id[RESPONSES_MAX_ID];
			char item_id[RESPONSES_MAX_ID];

			if (item == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
				return TAU_ERR_NOMEM;
			}
			split_tool_id(block->tool_call_id, call_id, sizeof(call_id), item_id,
						  sizeof(item_id));
			yyjson_mut_obj_add_strcpy(doc, item, "type", "function_call");
			if (replay_reasoning && item_id[0] != '\0') {
				yyjson_mut_obj_add_strcpy(doc, item, "id", item_id);
			}
			yyjson_mut_obj_add_strcpy(doc, item, "call_id", call_id);
			yyjson_mut_obj_add_strcpy(doc, item, "name",
									  block->tool_name != NULL ? block->tool_name : "");
			yyjson_mut_obj_add_strcpy(doc, item, "arguments",
									  block->arguments_json != NULL ? block->arguments_json
																	: "{}");
			yyjson_mut_arr_append(input, item);
		}
	}
	return TAU_OK;
}

static int append_input_tool_result(yyjson_mut_doc *doc, yyjson_mut_val *input,
									const tau_ai_message *message, tau_err *err) {
	size_t i;

	for (i = 0; i < message->content_len; i++) {
		const tau_ai_content *content = &message->content[i];
		yyjson_mut_val *item;
		bool has_image = false;
		size_t j;

		if (content->type != TAU_AI_CONTENT_TOOL_RESULT) {
			continue;
		}
		for (j = 0; j < content->part_len; j++) {
			if (content->parts[j].type == TAU_AI_CONTENT_IMAGE) {
				has_image = true;
			}
		}
		item = yyjson_mut_obj(doc);
		if (item == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
			return TAU_ERR_NOMEM;
		}
		{
			char call_id[RESPONSES_MAX_ID];

			split_tool_id(content->tool_call_id, call_id, sizeof(call_id), NULL, 0);
			yyjson_mut_obj_add_strcpy(doc, item, "type", "function_call_output");
			yyjson_mut_obj_add_strcpy(doc, item, "call_id", call_id);
		}
		if (!has_image) {
			const char *text = content->text != NULL && content->text[0] != '\0'
								   ? content->text
								   : "(no tool output)";
			yyjson_mut_obj_add_strcpy(doc, item, "output", text);
		} else {
			yyjson_mut_val *parts = yyjson_mut_arr(doc);
			if (parts == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
				return TAU_ERR_NOMEM;
			}
			for (j = 0; j < content->part_len; j++) {
				const tau_ai_content *part = &content->parts[j];
				if (part->type == TAU_AI_CONTENT_TEXT && part->text != NULL &&
					part->text_len != 0) {
					yyjson_mut_val *text = yyjson_mut_obj(doc);
					if (text == NULL) {
						tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
						return TAU_ERR_NOMEM;
					}
					yyjson_mut_obj_add_strcpy(doc, text, "type", "input_text");
					yyjson_mut_obj_add_strcpy(doc, text, "text", part->text);
					yyjson_mut_arr_append(parts, text);
				} else if (part->type == TAU_AI_CONTENT_IMAGE) {
					tau_str url;
					yyjson_mut_val *image;
					int rc;

					tau_str_init(&url);
					rc = build_image_url(part, &url, err);
					if (rc != TAU_OK) {
						tau_str_free(&url);
						return rc;
					}
					image = yyjson_mut_obj(doc);
					if (image == NULL) {
						tau_str_free(&url);
						tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
						return TAU_ERR_NOMEM;
					}
					yyjson_mut_obj_add_strcpy(doc, image, "type", "input_image");
					yyjson_mut_obj_add_strcpy(doc, image, "detail", "auto");
					yyjson_mut_obj_add_strcpy(doc, image, "image_url", tau_str_cstr(&url));
					yyjson_mut_arr_append(parts, image);
					tau_str_free(&url);
				}
			}
			yyjson_mut_obj_add_val(doc, item, "output", parts);
		}
		yyjson_mut_arr_append(input, item);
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
		tau_err_set(err, TAU_ERR_JSON, "openai-responses", "invalid tool parameters JSON");
		return NULL;
	}
	root = yyjson_doc_get_root(parsed);
	if (root == NULL || !yyjson_is_obj(root)) {
		tau_err_set(err, TAU_ERR_INVALID, "openai-responses",
					"tool parameters must be an object");
		yyjson_doc_free(parsed);
		return NULL;
	}
	copy = yyjson_val_mut_copy(doc, root);
	yyjson_doc_free(parsed);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "openai-responses",
					"out of memory copying tool parameters");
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

static int build_request(const tau_ai_openai_responses_options *options, tau_str *out,
						 tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *input;
	yyjson_mut_val *tools;
	tau_str system;
	const char *effort;
	char *text;
	size_t len = 0;
	size_t i;
	int rc = TAU_OK;

	doc = yyjson_mut_doc_new(NULL);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory building request");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	input = yyjson_mut_arr(doc);
	if (root == NULL || input == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory building request");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	yyjson_mut_obj_add_strcpy(doc, root, "model", options->model);
	yyjson_mut_obj_add_bool(doc, root, "stream", true);
	yyjson_mut_obj_add_bool(doc, root, "store", false);
	{
		uint32_t max_output = options->max_tokens != 0 ? options->max_tokens
													  : RESPONSES_DEFAULT_MAX_TOKENS;

		if (max_output < RESPONSES_MIN_OUTPUT_TOKENS) {
			max_output = RESPONSES_MIN_OUTPUT_TOKENS;
		}
		yyjson_mut_obj_add_uint(doc, root, "max_output_tokens", max_output);
	}
	if (options->has_temperature) {
		yyjson_mut_obj_add_real(doc, root, "temperature", options->temperature);
	}
	effort = reasoning_effort(options->thinking_level);
	if (effort != NULL) {
		yyjson_mut_val *reasoning = yyjson_mut_obj(doc);
		if (reasoning == NULL) {
			yyjson_mut_doc_free(doc);
			tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
			return TAU_ERR_NOMEM;
		}
		yyjson_mut_val *include = yyjson_mut_arr(doc);

		yyjson_mut_obj_add_strcpy(doc, reasoning, "effort", effort);
		yyjson_mut_obj_add_strcpy(doc, reasoning, "summary", "auto");
		yyjson_mut_obj_add_val(doc, root, "reasoning", reasoning);
		if (include != NULL) {
			yyjson_mut_arr_add_strcpy(doc, include, "reasoning.encrypted_content");
			yyjson_mut_obj_add_val(doc, root, "include", include);
		}
	} else if (options->thinking_level != NULL &&
			   strcmp(options->thinking_level, "off") == 0) {
		yyjson_mut_val *reasoning = yyjson_mut_obj(doc);
		if (reasoning == NULL) {
			yyjson_mut_doc_free(doc);
			tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory");
			return TAU_ERR_NOMEM;
		}
		yyjson_mut_obj_add_strcpy(doc, reasoning, "effort", "none");
		yyjson_mut_obj_add_val(doc, root, "reasoning", reasoning);
	}

	tau_str_init(&system);
	if (options->system_prompt != NULL &&
		tau_str_append_cstr(&system, options->system_prompt, err) != TAU_OK) {
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		tau_str_free(&system);
		yyjson_mut_doc_free(doc);
		return rc;
	}
	for (i = 0; i < options->message_len; i++) {
		if (options->messages[i].role != TAU_AI_ROLE_SYSTEM) {
			continue;
		}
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
	if (system.len != 0) {
		yyjson_mut_obj_add_strcpy(doc, root, "instructions", tau_str_cstr(&system));
	}
	tau_str_free(&system);

	for (i = 0; i < options->message_len; i++) {
		const tau_ai_message *message = &options->messages[i];

		if (message->role == TAU_AI_ROLE_ASSISTANT &&
			(message->stop_reason == TAU_AI_STOP_ERROR ||
			 message->stop_reason == TAU_AI_STOP_ABORTED)) {
			continue;
		}
		switch (message->role) {
		case TAU_AI_ROLE_SYSTEM:
			break;
		case TAU_AI_ROLE_USER:
			rc = append_input_user(doc, input, message, err);
			break;
		case TAU_AI_ROLE_ASSISTANT:
			rc = append_input_assistant(doc, input, message, err);
			break;
		case TAU_AI_ROLE_TOOL_RESULT:
			rc = append_input_tool_result(doc, input, message, err);
			break;
		}
		if (rc != TAU_OK) {
			yyjson_mut_doc_free(doc);
			return rc;
		}
	}
	if (yyjson_mut_arr_size(input) == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "openai-responses", "request has no input items");
		yyjson_mut_doc_free(doc);
		return TAU_ERR_INVALID;
	}
	yyjson_mut_obj_add_val(doc, root, "input", input);

	if (options->tool_len != 0) {
		tools = yyjson_mut_arr(doc);
		if (tools == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory building tools");
			yyjson_mut_doc_free(doc);
			return TAU_ERR_NOMEM;
		}
		for (i = 0; i < options->tool_len; i++) {
			const tau_ai_tool *tool = &options->tools[i];
			yyjson_mut_val *tool_obj = yyjson_mut_obj(doc);
			yyjson_mut_val *schema = copy_schema(doc, tool->parameters_json, err);
			if (tool_obj == NULL || schema == NULL) {
				if (err != NULL && err->code == TAU_OK) {
					tau_err_set(err, TAU_ERR_NOMEM, "openai-responses",
								"out of memory building tools");
				}
				yyjson_mut_doc_free(doc);
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			yyjson_mut_obj_add_strcpy(doc, tool_obj, "type", "function");
			yyjson_mut_obj_add_strcpy(doc, tool_obj, "name",
									  tool->name != NULL ? tool->name : "");
			if (tool->description != NULL) {
				yyjson_mut_obj_add_strcpy(doc, tool_obj, "description", tool->description);
			}
			yyjson_mut_obj_add_val(doc, tool_obj, "parameters", schema);
			yyjson_mut_arr_append(tools, tool_obj);
		}
		yyjson_mut_obj_add_val(doc, root, "tools", tools);
	}

	text = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &len);
	if (text == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "openai-responses", "failed to serialize request");
		yyjson_mut_doc_free(doc);
		return TAU_ERR_JSON;
	}
	rc = tau_str_set(out, text, len, err);
	free(text);
	yyjson_mut_doc_free(doc);
	return rc;
}

static char *build_url(const char *base_url) {
	const char *base = base_url != NULL ? base_url : RESPONSES_DEFAULT_BASE_URL;
	size_t len = strlen(base);
	bool trailing_slash = len != 0 && base[len - 1] == '/';
	const char *suffix;
	size_t suffix_len;
	char *url;

	if (len >= 10 && strcmp(base + len - 10, "/responses") == 0) {
		url = (char *)malloc(len + 1);
		if (url != NULL) {
			memcpy(url, base, len + 1);
		}
		return url;
	}
	suffix = trailing_slash ? "responses" : "/responses";
	suffix_len = strlen(suffix);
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
} responses_attempt_result;

static int responses_attempt(const tau_ai_openai_responses_options *options, const char *url,
							 const char *const *headers, const tau_str *body,
							 responses_attempt_result *out, tau_err *err) {
	responses_stream stream;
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
	request.total_timeout_ms = options->timeout_ms != 0
								   ? (long)options->timeout_ms
								   : (long)RESPONSES_DEFAULT_TIMEOUT_MS;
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

int tau_ai_openai_responses_stream(const tau_ai_openai_responses_options *options, tau_err *err) {
	tau_str body;
	char auth_header[1152];
	const char *headers[5];
	char *url = NULL;
	unsigned attempt;
	int header_len;
	int rc = TAU_OK;

	if (options == NULL || options->model == NULL || options->api_key == NULL ||
		options->on_event == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "openai-responses",
					"missing model, callback, or API key");
		return TAU_ERR_INVALID;
	}
	if (options->message_len != 0 && options->messages == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "openai-responses", "null message array");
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
		tau_err_set(err, TAU_ERR_NOMEM, "openai-responses", "out of memory building URL");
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
			tau_err_set(err, TAU_ERR_INVALID, "openai-responses",
						"API key header is too long");
			return TAU_ERR_INVALID;
		}
		headers[2] = auth_header;
	}
	headers[3] = NULL;

	for (attempt = 0;; attempt++) {
		responses_attempt_result result;
		tau_err delay_err;
		uint32_t delay_ms = 0;
		bool retryable = false;

		rc = responses_attempt(options, url, headers, &body, &result, err);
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
		} else if (result.status == 0 && (rc == TAU_ERR_IO || rc == TAU_ERR_TIMEOUT)) {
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
			tau_err_set(err, delay_err.code, "openai-responses", "%s. %s", delay_err.message,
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
