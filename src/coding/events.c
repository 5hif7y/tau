#include "coding/events.h"

#include "coding/session.h"
#include "core/base64.h"

#include "yyjson.h"

#include <stdlib.h>
#include <string.h>

static int add_str(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, const char *value,
				   tau_err *err) {
	if (!yyjson_mut_obj_add_strcpy(doc, obj, key, value != NULL ? value : "")) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_int(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, int64_t value,
				   tau_err *err) {
	if (!yyjson_mut_obj_add_int(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_real(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, double value,
					tau_err *err) {
	if (!yyjson_mut_obj_add_real(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_bool(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, bool value,
					tau_err *err) {
	if (!yyjson_mut_obj_add_bool(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_null(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, tau_err *err) {
	if (!yyjson_mut_obj_add_null(doc, obj, key)) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_val(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key,
				   yyjson_mut_val *value, tau_err *err) {
	if (!yyjson_mut_obj_add_val(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int serialize_doc(yyjson_mut_doc *doc, tau_str *out, tau_err *err) {
	char *text;
	size_t len = 0;
	int rc;

	text = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &len);
	if (text == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "events", "failed to serialize event JSON");
		return TAU_ERR_JSON;
	}
	rc = tau_str_set(out, text, len, err);
	free(text);
	return rc;
}

static int message_value(yyjson_mut_doc *doc, const tau_ai_message *message,
						 yyjson_mut_val **out, tau_err *err) {
	tau_str text;
	yyjson_doc *parsed;
	yyjson_val *root;
	yyjson_mut_val *copy;
	int rc;

	tau_str_init(&text);
	rc = tau_session_message_to_json(message, &text, err);
	if (rc != TAU_OK) {
		tau_str_free(&text);
		return rc;
	}
	parsed = yyjson_read(text.data, text.len, YYJSON_READ_NOFLAG);
	tau_str_free(&text);
	if (parsed == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "events", "failed to reparse message JSON");
		return TAU_ERR_JSON;
	}
	root = yyjson_doc_get_root(parsed);
	copy = yyjson_val_mut_copy(doc, root);
	yyjson_doc_free(parsed);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory copying message");
		return TAU_ERR_NOMEM;
	}
	*out = copy;
	return TAU_OK;
}

static int add_message(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key,
					   const tau_ai_message *message, tau_err *err) {
	yyjson_mut_val *value;
	int rc;

	if (message == NULL) {
		return add_null(doc, obj, key, err);
	}
	rc = message_value(doc, message, &value, err);
	if (rc != TAU_OK) {
		return rc;
	}
	return add_val(doc, obj, key, value, err);
}

static int add_messages(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key,
						const tau_ai_message *messages, size_t count, tau_err *err) {
	yyjson_mut_val *array = yyjson_mut_arr(doc);
	size_t i;
	int rc;

	if (array == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building messages");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < count; i++) {
		yyjson_mut_val *value;

		rc = message_value(doc, &messages[i], &value, err);
		if (rc != TAU_OK) {
			return rc;
		}
		if (!yyjson_mut_arr_append(array, value)) {
			tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building messages");
			return TAU_ERR_NOMEM;
		}
	}
	return add_val(doc, obj, key, array, err);
}

static int usage_value(yyjson_mut_doc *doc, const tau_ai_usage *usage, yyjson_mut_val **out,
					   tau_err *err) {
	yyjson_mut_val *obj = yyjson_mut_obj(doc);
	yyjson_mut_val *cost;
	int rc;

	if (obj == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building usage");
		return TAU_ERR_NOMEM;
	}
	rc = add_int(doc, obj, "input", (int64_t)usage->input, err);
	if (rc == TAU_OK) {
		rc = add_int(doc, obj, "output", (int64_t)usage->output, err);
	}
	if (rc == TAU_OK) {
		rc = add_int(doc, obj, "cacheRead", (int64_t)usage->cache_read, err);
	}
	if (rc == TAU_OK) {
		rc = add_int(doc, obj, "cacheWrite", (int64_t)usage->cache_write, err);
	}
	if (rc == TAU_OK) {
		rc = add_int(doc, obj, "totalTokens", (int64_t)(usage->input + usage->output), err);
	}
	if (rc != TAU_OK) {
		return rc;
	}
	cost = yyjson_mut_obj(doc);
	if (cost == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building usage");
		return TAU_ERR_NOMEM;
	}
	rc = add_real(doc, cost, "input", usage->cost_input, err);
	if (rc == TAU_OK) {
		rc = add_real(doc, cost, "output", usage->cost_output, err);
	}
	if (rc == TAU_OK) {
		rc = add_real(doc, cost, "cacheRead", usage->cost_cache_read, err);
	}
	if (rc == TAU_OK) {
		rc = add_real(doc, cost, "cacheWrite", usage->cost_cache_write, err);
	}
	if (rc == TAU_OK) {
		rc = add_real(doc, cost, "total", usage->cost_total, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, obj, "cost", cost, err);
	}
	if (rc != TAU_OK) {
		return rc;
	}
	*out = obj;
	return TAU_OK;
}

static yyjson_mut_val *empty_object(yyjson_mut_doc *doc) {
	return yyjson_mut_obj(doc);
}

static int args_value(yyjson_mut_doc *doc, const char *arguments_json, yyjson_mut_val **out,
					  tau_err *err) {
	yyjson_doc *parsed;
	yyjson_val *root;
	yyjson_mut_val *copy;

	if (arguments_json == NULL || arguments_json[0] == '\0') {
		*out = empty_object(doc);
		return *out != NULL ? TAU_OK : TAU_ERR_NOMEM;
	}
	parsed = yyjson_read(arguments_json, strlen(arguments_json), YYJSON_READ_NOFLAG);
	if (parsed == NULL) {
		*out = empty_object(doc);
		return *out != NULL ? TAU_OK : TAU_ERR_NOMEM;
	}
	root = yyjson_doc_get_root(parsed);
	if (root == NULL || !yyjson_is_obj(root)) {
		yyjson_doc_free(parsed);
		*out = empty_object(doc);
		return *out != NULL ? TAU_OK : TAU_ERR_NOMEM;
	}
	copy = yyjson_val_mut_copy(doc, root);
	yyjson_doc_free(parsed);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory copying tool args");
		return TAU_ERR_NOMEM;
	}
	*out = copy;
	return TAU_OK;
}

static int content_part_value(yyjson_mut_doc *doc, const tau_ai_content *content,
							  yyjson_mut_val **out, tau_err *err) {
	yyjson_mut_val *obj = yyjson_mut_obj(doc);

	if (obj == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building content");
		return TAU_ERR_NOMEM;
	}
	if (content->type == TAU_AI_CONTENT_TEXT) {
		if (add_str(doc, obj, "type", "text", err) != TAU_OK ||
			add_str(doc, obj, "text", content->text, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	} else if (content->type == TAU_AI_CONTENT_IMAGE) {
		/* Events carry image data as base64, like pi's content blocks. */
		tau_str encoded;
		int rc;

		tau_str_init(&encoded);
		rc = tau_base64_encode(content->data, content->data_len, &encoded, err);
		if (rc != TAU_OK) {
			tau_str_free(&encoded);
			return rc;
		}
		rc = add_str(doc, obj, "type", "image", err);
		if (rc == TAU_OK) {
			rc = add_str(doc, obj, "data", tau_str_cstr(&encoded), err);
		}
		if (rc == TAU_OK) {
			rc = add_str(doc, obj, "mimeType", content->mime_type, err);
		}
		tau_str_free(&encoded);
		if (rc != TAU_OK) {
			return rc;
		}
	} else {
		if (add_str(doc, obj, "type", tau_ai_content_type_name(content->type), err) != TAU_OK ||
			add_str(doc, obj, "text", content->text, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	*out = obj;
	return TAU_OK;
}

static int tool_result_value(yyjson_mut_doc *doc, const tau_agent_tool_result *result,
							 yyjson_mut_val **out, tau_err *err) {
	yyjson_mut_val *obj = yyjson_mut_obj(doc);
	yyjson_mut_val *content = yyjson_mut_arr(doc);
	size_t i;
	int rc;

	if (obj == NULL || content == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building tool result");
		return TAU_ERR_NOMEM;
	}
	if (result != NULL) {
		if (result->text != NULL) {
			tau_ai_content text;

			memset(&text, 0, sizeof(text));
			text.type = TAU_AI_CONTENT_TEXT;
			text.text = result->text;
			text.text_len = result->text_len;
			{
				yyjson_mut_val *part;
				rc = content_part_value(doc, &text, &part, err);
				if (rc != TAU_OK) {
					return rc;
				}
				if (!yyjson_mut_arr_append(content, part)) {
					tau_err_set(err, TAU_ERR_NOMEM, "events",
								"out of memory building tool result");
					return TAU_ERR_NOMEM;
				}
			}
		}
		for (i = 0; i < result->part_len; i++) {
			yyjson_mut_val *part;

			rc = content_part_value(doc, &result->parts[i], &part, err);
			if (rc != TAU_OK) {
				return rc;
			}
			if (!yyjson_mut_arr_append(content, part)) {
				tau_err_set(err, TAU_ERR_NOMEM, "events",
							"out of memory building tool result");
				return TAU_ERR_NOMEM;
			}
		}
	}
	if (add_val(doc, obj, "content", content, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (result != NULL && result->details_json != NULL) {
		yyjson_doc *parsed = yyjson_read(result->details_json, strlen(result->details_json),
										 YYJSON_READ_NOFLAG);

		if (parsed != NULL) {
			yyjson_val *root = yyjson_doc_get_root(parsed);
			yyjson_mut_val *copy = yyjson_val_mut_copy(doc, root);

			yyjson_doc_free(parsed);
			if (copy == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory copying details");
				return TAU_ERR_NOMEM;
			}
			if (add_val(doc, obj, "details", copy, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		}
	}
	if (result != NULL) {
		if (add_bool(doc, obj, "isError", result->is_error, err) != TAU_OK ||
			add_bool(doc, obj, "terminate", result->terminate, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	*out = obj;
	return TAU_OK;
}

static int assistant_event_value(yyjson_mut_doc *doc, const tau_agent_event *event,
								 yyjson_mut_val **out, tau_err *err) {
	const tau_ai_event *ai = event->ai_event;
	yyjson_mut_val *obj = yyjson_mut_obj(doc);

	if (obj == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	if (ai == NULL) {
		if (add_str(doc, obj, "type", "unknown", err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		*out = obj;
		return TAU_OK;
	}
	if (add_str(doc, obj, "type", tau_ai_event_type_name(ai->type), err) != TAU_OK ||
		add_int(doc, obj, "contentIndex", (int64_t)ai->content_index, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (ai->delta != NULL && add_str(doc, obj, "delta", ai->delta, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (ai->text != NULL && add_str(doc, obj, "text", ai->text, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (ai->type == TAU_AI_EVENT_TOOLCALL_START) {
		const tau_ai_content *call = ai->tool_call;

		if (call == NULL && ai->partial != NULL && ai->content_index < ai->partial->content_len) {
			call = &ai->partial->content[ai->content_index];
		}
		if (call != NULL) {
			if (add_str(doc, obj, "id", call->tool_call_id, err) != TAU_OK ||
				add_str(doc, obj, "toolName", call->tool_name, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		}
	}
	if (ai->type == TAU_AI_EVENT_DONE) {
		if (add_str(doc, obj, "reason", tau_ai_stop_reason_name(ai->reason), err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	if (ai->type == TAU_AI_EVENT_ERROR) {
		if (ai->error != NULL && add_str(doc, obj, "errorMessage", ai->error->message, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	*out = obj;
	return TAU_OK;
}

int tau_agent_event_to_json(const tau_agent_event *event, tau_str *out, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	const char *type;
	int rc;

	if (event == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "events", "null event or output");
		return TAU_ERR_INVALID;
	}
	doc = yyjson_mut_doc_new(NULL);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	if (root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "events", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	type = tau_agent_event_type_name(event->type);
	if (add_str(doc, root, "type", type, err) != TAU_OK) {
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		goto done;
	}
	switch (event->type) {
	case TAU_AGENT_EVENT_START:
	case TAU_AGENT_EVENT_TURN_START:
		rc = TAU_OK;
		break;
	case TAU_AGENT_EVENT_END:
		rc = add_messages(doc, root, "messages", event->messages, event->message_len, err);
		break;
	case TAU_AGENT_EVENT_TURN_END:
		rc = add_message(doc, root, "message", event->message, err);
		if (rc == TAU_OK) {
			rc = add_messages(doc, root, "toolResults", event->tool_results,
							  event->tool_result_len, err);
		}
		break;
	case TAU_AGENT_EVENT_MESSAGE_START:
	case TAU_AGENT_EVENT_MESSAGE_END:
		rc = add_message(doc, root, "message", event->message, err);
		break;
	case TAU_AGENT_EVENT_MESSAGE_UPDATE: {
		yyjson_mut_val *usage = NULL;
		yyjson_mut_val *assistant_event = NULL;
		tau_ai_usage zero;

		memset(&zero, 0, sizeof(zero));
		rc = usage_value(doc, event->message != NULL ? &event->message->usage : &zero, &usage,
						 err);
		if (rc == TAU_OK) {
			rc = add_val(doc, root, "usage", usage, err);
		}
		if (rc == TAU_OK) {
			rc = assistant_event_value(doc, event, &assistant_event, err);
		}
		if (rc == TAU_OK) {
			rc = add_val(doc, root, "assistantMessageEvent", assistant_event, err);
		}
		break;
	}
	case TAU_AGENT_EVENT_TOOL_EXECUTION_START: {
		yyjson_mut_val *args;

		if (event->tool_call == NULL) {
			rc = TAU_ERR_INVALID;
			tau_err_set(err, rc, "events", "tool execution start without tool call");
			break;
		}
		if (add_str(doc, root, "toolCallId", event->tool_call->id, err) != TAU_OK ||
			add_str(doc, root, "toolName", event->tool_call->name, err) != TAU_OK) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			break;
		}
		rc = args_value(doc, event->tool_call->arguments_json, &args, err);
		if (rc == TAU_OK) {
			rc = add_val(doc, root, "args", args, err);
		}
		break;
	}
	case TAU_AGENT_EVENT_TOOL_EXECUTION_UPDATE: {
		yyjson_mut_val *args;
		yyjson_mut_val *partial;

		if (event->tool_call == NULL) {
			rc = TAU_ERR_INVALID;
			tau_err_set(err, rc, "events", "tool execution update without tool call");
			break;
		}
		if (add_str(doc, root, "toolCallId", event->tool_call->id, err) != TAU_OK ||
			add_str(doc, root, "toolName", event->tool_call->name, err) != TAU_OK) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			break;
		}
		rc = args_value(doc, event->tool_call->arguments_json, &args, err);
		if (rc == TAU_OK) {
			rc = add_val(doc, root, "args", args, err);
		}
		if (rc == TAU_OK) {
			rc = tool_result_value(doc, event->tool_result, &partial, err);
		}
		if (rc == TAU_OK) {
			rc = add_val(doc, root, "partialResult", partial, err);
		}
		break;
	}
	case TAU_AGENT_EVENT_TOOL_EXECUTION_END: {
		yyjson_mut_val *result;

		if (event->tool_call == NULL) {
			rc = TAU_ERR_INVALID;
			tau_err_set(err, rc, "events", "tool execution end without tool call");
			break;
		}
		if (add_str(doc, root, "toolCallId", event->tool_call->id, err) != TAU_OK ||
			add_str(doc, root, "toolName", event->tool_call->name, err) != TAU_OK) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			break;
		}
		rc = tool_result_value(doc, event->tool_result, &result, err);
		if (rc == TAU_OK) {
			rc = add_val(doc, root, "result", result, err);
		}
		if (rc == TAU_OK) {
			rc = add_bool(doc, root, "isError", event->is_error, err);
		}
		if (rc == TAU_OK) {
			rc = add_int(doc, root, "durationMs", (int64_t)event->duration_ms, err);
		}
		break;
	}
	default:
		rc = TAU_ERR_INVALID;
		tau_err_set(err, rc, "events", "unknown agent event");
		break;
	}
done:
	if (rc == TAU_OK) {
		yyjson_mut_doc_set_root(doc, root);
		rc = serialize_doc(doc, out, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}
