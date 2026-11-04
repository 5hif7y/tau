#include "agent/agent.h"
#include "agent/loop.h"
#include "ai/faux.h"
#include "ai/provider.h"
#include "platform/thread.h"
#include "test.h"
#include "yyjson.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REC_MAX 256

typedef struct {
	tau_agent_event_type types[REC_MAX];
	tau_ai_role roles[REC_MAX];
	tau_ai_event_type ai_types[REC_MAX];
	size_t type_count;
	size_t ai_type_count;
	size_t message_start_count;
	size_t message_end_count;
	size_t turn_start_count;
	size_t turn_end_count;
	size_t tool_start_count;
	size_t tool_update_count;
	size_t tool_end_count;
	char tool_events[32];
	size_t tool_event_count;
	char tool_text[16][128];
	bool tool_error[16];
	size_t tool_result_count;
	char error[128];
	tau_ai_stop_reason last_stop;
	size_t finish_calls;
	size_t finish_tool_results;
	size_t finish_message_end_count;
	size_t finish_turn_end_count;
	tau_ai_role finish_last_role;
} agent_ctx;

typedef struct {
	tau_ai_message steering;
	int calls;
} next_steer_ctx;

typedef struct {
	tau_agent *agent;
	bool abort_observed;
	int message_starts;
	int message_ends;
} cancel_ctx;

typedef struct {
	int calls;
	int mode;
	const char *first_text;
	const char *second_text;
	int execute_count;
	int before_count;
	int after_count;
	int prepare_request_count;
	int prepare_next_count;
	size_t next_tool_results;
	tau_ai_stop_reason next_stop;
	tau_ai_message next_message;
	char last_model[64];
	char last_system[64];
	char last_thinking[64];
	uint32_t last_max_tokens;
	char request_models[4][64];
	char request_thinking[4][64];
	size_t request_message_count[4];
	char request_first_text[4][64];
	char request_last_text[4][64];
	int request_log_count;
	bool terminate_all;
	bool terminate_first;
	const char *next_model;
	tau_agent_tool next_tools[2];
	size_t next_tool_len;
	tau_ai_message next_context_message;
} script_ctx;

enum {
	SCRIPT_TEXT,
	SCRIPT_TOOL_THEN_TEXT,
	SCRIPT_MULTI_TOOL,
	SCRIPT_PARALLEL_TOOLS,
	SCRIPT_EDIT_TOOL,
	SCRIPT_TWO_TOOLS,
	SCRIPT_LENGTH_TOOL,
	SCRIPT_REPLACEMENT_TOOLS,
	SCRIPT_ERROR,
	SCRIPT_ERROR_EVENT_ONLY
};

static void copy_str(char *dst, size_t cap, const char *src) {
	size_t len;

	if (src == NULL) {
		return;
	}
	len = strlen(src);
	if (len >= cap) {
		len = cap - 1;
	}
	memcpy(dst, src, len);
	dst[len] = '\0';
}

static const char *message_text(const tau_ai_message *message) {
	size_t i;

	if (message == NULL) {
		return "";
	}
	for (i = 0; i < message->content_len; i++) {
		if (message->content[i].type == TAU_AI_CONTENT_TEXT) {
			return message->content[i].text != NULL ? message->content[i].text : "";
		}
	}
	return "";
}

static void record(const tau_agent_event *event, void *ctx) {
	agent_ctx *rec = (agent_ctx *)ctx;

	if (rec->type_count < REC_MAX) {
		rec->types[rec->type_count] = event->type;
		rec->roles[rec->type_count] =
			event->message != NULL ? event->message->role : TAU_AI_ROLE_SYSTEM;
		rec->type_count++;
	}
	switch (event->type) {
	case TAU_AGENT_EVENT_MESSAGE_START:
		rec->message_start_count++;
		break;
	case TAU_AGENT_EVENT_MESSAGE_UPDATE:
		if (event->ai_event != NULL && rec->ai_type_count < REC_MAX) {
			rec->ai_types[rec->ai_type_count++] = event->ai_event->type;
		}
		break;
	case TAU_AGENT_EVENT_MESSAGE_END:
		rec->message_end_count++;
		if (event->message != NULL && event->message->role == TAU_AI_ROLE_ASSISTANT) {
			rec->last_stop = event->message->stop_reason;
			if (event->message->error_message != NULL) {
				copy_str(rec->error, sizeof(rec->error), event->message->error_message);
			}
		}
		break;
	case TAU_AGENT_EVENT_TURN_START:
		rec->turn_start_count++;
		break;
	case TAU_AGENT_EVENT_TURN_END:
		rec->turn_end_count++;
		if (event->message != NULL) {
			rec->last_stop = event->message->stop_reason;
		}
		break;
	case TAU_AGENT_EVENT_TOOL_EXECUTION_START:
		rec->tool_start_count++;
		if (rec->tool_event_count + 1 < sizeof(rec->tool_events)) {
			rec->tool_events[rec->tool_event_count++] = 'S';
			rec->tool_events[rec->tool_event_count] = '\0';
		}
		break;
	case TAU_AGENT_EVENT_TOOL_EXECUTION_UPDATE:
		rec->tool_update_count++;
		break;
	case TAU_AGENT_EVENT_TOOL_EXECUTION_END:
		rec->tool_end_count++;
		if (rec->tool_event_count + 1 < sizeof(rec->tool_events)) {
			rec->tool_events[rec->tool_event_count++] = 'E';
			rec->tool_events[rec->tool_event_count] = '\0';
		}
		if (rec->tool_result_count < 16) {
			size_t index = rec->tool_result_count++;
			rec->tool_error[index] = event->is_error;
			if (event->tool_result != NULL && event->tool_result->text != NULL) {
				copy_str(rec->tool_text[index], sizeof(rec->tool_text[index]),
						 event->tool_result->text);
			}
		}
		break;
	default:
		break;
	}
}

static void init_message(tau_ai_message *message, tau_ai_role role, const char *text) {
	tau_ai_content *content;
	tau_err err;

	tau_ai_message_init(message, role, 0);
	content = tau_ai_message_add(message, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, text, strlen(text), &err), TAU_OK);
	}
}

static void emit_start(tau_ai_event_cb cb, void *ctx, tau_ai_message *message) {
	tau_ai_event event;

	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_START;
	event.partial = message;
	cb(&event, ctx);
}

static void emit_text(tau_ai_event_cb cb, void *ctx, tau_ai_message *message, size_t index) {
	tau_ai_content *content = &message->content[index];
	tau_ai_event event;

	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_TEXT_START;
	event.content_index = index;
	event.partial = message;
	event.text = content->text;
	event.text_len = content->text_len;
	cb(&event, ctx);

	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_TEXT_DELTA;
	event.content_index = index;
	event.partial = message;
	event.delta = content->text;
	event.delta_len = content->text_len;
	cb(&event, ctx);

	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_TEXT_END;
	event.content_index = index;
	event.partial = message;
	event.text = content->text;
	event.text_len = content->text_len;
	cb(&event, ctx);
}

static void emit_tool_call(tau_ai_event_cb cb, void *ctx, tau_ai_message *message, size_t index) {
	tau_ai_content *content = &message->content[index];
	tau_ai_event event;
	size_t args_len = strlen(content->arguments_json);

	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_TOOLCALL_START;
	event.content_index = index;
	event.partial = message;
	event.tool_call = content;
	cb(&event, ctx);

	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_TOOLCALL_DELTA;
	event.content_index = index;
	event.partial = message;
	event.tool_call = content;
	event.delta = content->arguments_json;
	event.delta_len = args_len;
	cb(&event, ctx);

	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_TOOLCALL_END;
	event.content_index = index;
	event.partial = message;
	event.tool_call = content;
	cb(&event, ctx);
}

static void emit_done(tau_ai_event_cb cb, void *ctx, tau_ai_message *message) {
	tau_ai_event event;

	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_DONE;
	event.message = message;
	event.partial = message;
	event.reason = message->stop_reason;
	cb(&event, ctx);
}

static int add_tool_call(tau_ai_message *message, const char *id, const char *name,
						 const char *args, tau_err *err) {
	tau_ai_content *content = tau_ai_message_add(message, TAU_AI_CONTENT_TOOL_CALL, err);

	if (content == NULL) {
		return TAU_ERR_NOMEM;
	}
	return tau_ai_content_set_tool_call(content, id, name, args, err);
}

static void cancel_record(const tau_agent_event *event, void *ctx) {
	cancel_ctx *cancel = (cancel_ctx *)ctx;

	if (event->type == TAU_AGENT_EVENT_MESSAGE_START) {
		cancel->message_starts++;
		if (event->message != NULL && event->message->role == TAU_AI_ROLE_ASSISTANT) {
			tau_agent_abort(cancel->agent);
		}
	} else if (event->type == TAU_AGENT_EVENT_MESSAGE_END) {
		cancel->message_ends++;
	}
}

static int cancel_stream(void *userdata, const tau_ai_request *request, tau_ai_event_cb cb,
						 void *ctx, tau_err *err) {
	cancel_ctx *cancel = (cancel_ctx *)userdata;
	tau_ai_message message;
	tau_ai_content *content;
	tau_ai_event event;
	tau_err cancel_err;
	int rc;

	tau_ai_message_init(&message, TAU_AI_ROLE_ASSISTANT, 0);
	content = tau_ai_message_add(&message, TAU_AI_CONTENT_TEXT, err);
	if (content == NULL || tau_ai_content_set_text(content, "partial", 7, err) != TAU_OK) {
		tau_ai_message_free(&message);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_START;
	event.partial = &message;
	cb(&event, ctx);
	cancel->abort_observed =
		request != NULL && request->should_abort != NULL &&
		request->should_abort(request->abort_ctx);
	tau_err_set(&cancel_err, TAU_ERR_CANCELED, "test", "Operation aborted");
	memset(&event, 0, sizeof(event));
	event.type = TAU_AI_EVENT_ERROR;
	event.message = &message;
	event.partial = &message;
	event.reason = TAU_AI_STOP_ERROR;
	event.error = &cancel_err;
	cb(&event, ctx);
	rc = TAU_ERR_CANCELED;
	tau_ai_message_free(&message);
	return rc;
}

static int keep_last_context(tau_agent *agent, tau_ai_request *request, void *userdata,
							 tau_err *err) {
	int *calls = (int *)userdata;

	(void)agent;
	(void)err;
	(*calls)++;
	if (request != NULL && request->message_len > 1) {
		request->messages = &request->messages[request->message_len - 1];
		request->message_len = 1;
	}
	return TAU_OK;
}

static int script_stream(void *userdata, const tau_ai_request *request, tau_ai_event_cb cb,
						 void *ctx, tau_err *err) {
	script_ctx *script = (script_ctx *)userdata;
	tau_ai_message message;
	tau_ai_content *content;
	size_t i;
	int rc;

	if (request != NULL) {
		copy_str(script->last_model, sizeof(script->last_model), request->model);
		copy_str(script->last_system, sizeof(script->last_system), request->system_prompt);
		copy_str(script->last_thinking, sizeof(script->last_thinking),
				 request->thinking_level);
		script->last_max_tokens = request->max_tokens;
		if (script->request_log_count < 4) {
			int index = script->request_log_count;

			copy_str(script->request_models[index], sizeof(script->request_models[0]),
					 request->model);
			copy_str(script->request_thinking[index], sizeof(script->request_thinking[0]),
					 request->thinking_level);
			script->request_message_count[index] = request->message_len;
			if (request->message_len != 0 && request->messages != NULL) {
				copy_str(script->request_first_text[index],
						 sizeof(script->request_first_text[0]),
						 message_text(&request->messages[0]));
				copy_str(script->request_last_text[index],
						 sizeof(script->request_last_text[0]),
						 message_text(&request->messages[request->message_len - 1]));
			}
			script->request_log_count++;
		}
	}
	tau_ai_message_init(&message, TAU_AI_ROLE_ASSISTANT, 0);
	rc = tau_ai_message_set_meta(&message, "script", "script-model", err);
	if (rc != TAU_OK) {
		tau_ai_message_free(&message);
		return rc;
	}
	if (script->mode == SCRIPT_ERROR || script->mode == SCRIPT_ERROR_EVENT_ONLY) {
		tau_err provider_error;
		tau_ai_event event;

		if (script->mode == SCRIPT_ERROR) {
			rc = tau_ai_message_set_error(&message, "boom", err);
			if (rc != TAU_OK) {
				tau_ai_message_free(&message);
				return rc;
			}
			emit_start(cb, ctx, &message);
		}
		tau_err_set(&provider_error, TAU_ERR_PROVIDER, "script", "boom");
		memset(&event, 0, sizeof(event));
		event.type = TAU_AI_EVENT_ERROR;
		if (script->mode == SCRIPT_ERROR) {
			event.message = &message;
			event.partial = &message;
		}
		event.reason = TAU_AI_STOP_ERROR;
		event.error = &provider_error;
		cb(&event, ctx);
		tau_ai_message_free(&message);
		script->calls++;
		return TAU_OK;
	}
	if (script->mode == SCRIPT_TOOL_THEN_TEXT && script->calls == 0) {
		rc = add_tool_call(&message, "call_echo", "echo", "{\"text\":\"hi\"}", err);
		if (rc != TAU_OK) {
			tau_ai_message_free(&message);
			return rc;
		}
		message.stop_reason = TAU_AI_STOP_TOOL_USE;
	} else if (script->mode == SCRIPT_MULTI_TOOL && script->calls == 0) {
		rc = add_tool_call(&message, "call_missing", "missing", "{}", err);
		if (rc == TAU_OK) {
			rc = add_tool_call(&message, "call_echo_missing", "echo", "{}", err);
		}
		if (rc == TAU_OK) {
			rc = add_tool_call(&message, "call_blocked", "blocked", "{\"text\":\"x\"}", err);
		}
		if (rc == TAU_OK) {
			rc = add_tool_call(&message, "call_echo_ok", "echo", "{\"text\":\"ok\"}", err);
		}
		if (rc != TAU_OK) {
			tau_ai_message_free(&message);
			return rc;
		}
		message.stop_reason = TAU_AI_STOP_TOOL_USE;
	} else if (script->mode == SCRIPT_PARALLEL_TOOLS && script->calls == 0) {
		rc = add_tool_call(&message, "call_a", "echo", "{\"text\":\"a\"}", err);
		if (rc == TAU_OK) {
			rc = add_tool_call(&message, "call_missing", "missing", "{}", err);
		}
		if (rc == TAU_OK) {
			rc = add_tool_call(&message, "call_b", "echo", "{\"text\":\"b\"}", err);
		}
		if (rc != TAU_OK) {
			tau_ai_message_free(&message);
			return rc;
		}
		message.stop_reason = TAU_AI_STOP_TOOL_USE;
	} else if (script->mode == SCRIPT_EDIT_TOOL && script->calls == 0) {
		rc = add_tool_call(&message, "call_edit", "edit",
						   "{\"oldText\":\"before\",\"newText\":\"after\"}", err);
		if (rc != TAU_OK) {
			tau_ai_message_free(&message);
			return rc;
		}
		message.stop_reason = TAU_AI_STOP_TOOL_USE;
	} else if (script->mode == SCRIPT_TWO_TOOLS && script->calls == 0) {
		rc = add_tool_call(&message, "call_a", "echo", "{\"text\":\"a\"}", err);
		if (rc == TAU_OK) {
			rc = add_tool_call(&message, "call_b", "echo", "{\"text\":\"b\"}", err);
		}
		if (rc != TAU_OK) {
			tau_ai_message_free(&message);
			return rc;
		}
		message.stop_reason = TAU_AI_STOP_TOOL_USE;
	} else if (script->mode == SCRIPT_LENGTH_TOOL && script->calls == 0) {
		rc = add_tool_call(&message, "call_length", "echo", "{\"text\":\"cut\"}", err);
		if (rc != TAU_OK) {
			tau_ai_message_free(&message);
			return rc;
		}
		message.stop_reason = TAU_AI_STOP_LENGTH;
	} else if (script->mode == SCRIPT_REPLACEMENT_TOOLS && script->calls < 2) {
		const char *name = script->calls == 0 ? "echo" : "echo2";
		const char *text = script->calls == 0 ? "first" : "second";

		{
			char arguments[64];
			(void)snprintf(arguments, sizeof(arguments), "{\"text\":\"%s\"}", text);
			rc = add_tool_call(&message, script->calls == 0 ? "call_first" : "call_second",
							   name, arguments, err);
		}
		if (rc != TAU_OK) {
			tau_ai_message_free(&message);
			return rc;
		}
		message.stop_reason = TAU_AI_STOP_TOOL_USE;
	} else {
		const char *text = script->calls == 0
							   ? (script->first_text != NULL ? script->first_text : "reply")
							   : (script->second_text != NULL ? script->second_text : "reply");
		content = tau_ai_message_add(&message, TAU_AI_CONTENT_TEXT, err);
		if (content == NULL ||
			tau_ai_content_set_text(content, text, strlen(text), err) != TAU_OK) {
			tau_ai_message_free(&message);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		message.stop_reason = TAU_AI_STOP_STOP;
	}
	emit_start(cb, ctx, &message);
	for (i = 0; i < message.content_len; i++) {
		if (message.content[i].type == TAU_AI_CONTENT_TEXT) {
			emit_text(cb, ctx, &message, i);
		} else if (message.content[i].type == TAU_AI_CONTENT_TOOL_CALL) {
			emit_tool_call(cb, ctx, &message, i);
		}
	}
	emit_done(cb, ctx, &message);
	tau_ai_message_free(&message);
	script->calls++;
	return TAU_OK;
}

static tau_agent *make_agent(script_ctx *script, agent_ctx *rec, const tau_agent_tool *tools,
							 size_t tool_len, tau_err *err) {
	tau_agent_config config;

	memset(&config, 0, sizeof(config));
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = tool_len;
	config.tool_mode = TAU_AGENT_TOOL_SEQUENTIAL;
	config.steering_mode = TAU_AGENT_QUEUE_ALL;
	config.follow_up_mode = TAU_AGENT_QUEUE_ALL;
	config.stream = script_stream;
	config.stream_userdata = script;
	config.on_event = record;
	config.event_ctx = rec;
	return tau_agent_new(&config, err);
}

static int echo_execute(tau_agent *agent, const tau_agent_tool_call *call,
						tau_agent_tool_result *result, void *userdata, tau_err *err) {
	script_ctx *script = (script_ctx *)userdata;
	yyjson_doc *doc;
	yyjson_val *root;
	yyjson_val *text;
	char buffer[128];

	script->execute_count++;
	doc = yyjson_read(call->arguments_json, strlen(call->arguments_json), YYJSON_READ_NOFLAG);
	if (doc == NULL) {
		return tau_agent_tool_result_set_error(result, "bad args", 8, err);
	}
	root = yyjson_doc_get_root(doc);
	text = yyjson_obj_get(root, "text");
	if (text == NULL || !yyjson_is_str(text)) {
		yyjson_doc_free(doc);
		return tau_agent_tool_result_set_error(result, "missing text", 12, err);
	}
	(void)snprintf(buffer, sizeof(buffer), "echo:%s", yyjson_get_str(text));
	if (script->terminate_all ||
		(script->terminate_first && strcmp(yyjson_get_str(text), "a") == 0)) {
		result->terminate = true;
	}
	yyjson_doc_free(doc);
	tau_agent_tool_update(agent, call, "partial", 7);
	return tau_agent_tool_result_set_text(result, buffer, strlen(buffer), err);
}

static int raw_execute(tau_agent *agent, const tau_agent_tool_call *call,
					   tau_agent_tool_result *result, void *userdata, tau_err *err) {
	script_ctx *script = (script_ctx *)userdata;
	yyjson_doc *doc;
	yyjson_val *root;
	yyjson_val *text;
	int rc;

	(void)agent;
	script->execute_count++;
	doc = yyjson_read(call->arguments_json, strlen(call->arguments_json), YYJSON_READ_NOFLAG);
	if (doc == NULL) {
		return tau_agent_tool_result_set_error(result, "bad args", 8, err);
	}
	root = yyjson_doc_get_root(doc);
	text = yyjson_obj_get(root, "text");
	if (text == NULL || !yyjson_is_num(text)) {
		yyjson_doc_free(doc);
		return tau_agent_tool_result_set_error(result, "expected number", 15, err);
	}
	yyjson_doc_free(doc);
	rc = tau_agent_tool_result_set_text(result, "mutated", 7, err);
	return rc;
}

static void mutate_before_hook(tau_agent *agent, tau_agent_tool_call *call,
							   const char *args_json,
							   tau_agent_before_tool_decision *decision, void *userdata) {
	script_ctx *script = (script_ctx *)userdata;

	(void)agent;
	(void)args_json;
	(void)decision;
	script->before_count++;
	call->arguments_json = "{\"text\":123}";
}

static int image_execute(tau_agent *agent, const tau_agent_tool_call *call,
						 tau_agent_tool_result *result, void *userdata, tau_err *err) {
	static const unsigned char image[] = {0x01, 0x02, 0x03};
	script_ctx *script = (script_ctx *)userdata;
	int rc;

	(void)agent;
	(void)call;
	script->execute_count++;
	rc = tau_agent_tool_result_add_text(result, "caption", 7, err);
	if (rc == TAU_OK) {
		rc = tau_agent_tool_result_add_image(result, "image/png", image, sizeof(image), err);
	}
	return rc;
}

static int prepare_edit_arguments(const char *arguments_json, tau_str *out, void *userdata,
								  tau_err *err) {
	(void)userdata;
	if (arguments_json != NULL && strstr(arguments_json, "\"edits\"") != NULL) {
		return TAU_OK;
	}
	return tau_str_append_cstr(out,
							   "{\"edits\":[{\"oldText\":\"before\",\"newText\":\"after\"}]}",
							   err);
}

static int edit_execute(tau_agent *agent, const tau_agent_tool_call *call,
						tau_agent_tool_result *result, void *userdata, tau_err *err) {
	script_ctx *script = (script_ctx *)userdata;
	yyjson_doc *doc;
	yyjson_val *root;
	yyjson_val *edits;
	int rc;

	(void)agent;
	script->execute_count++;
	doc = yyjson_read(call->arguments_json, strlen(call->arguments_json), YYJSON_READ_NOFLAG);
	if (doc == NULL) {
		return tau_agent_tool_result_set_error(result, "bad args", 8, err);
	}
	root = yyjson_doc_get_root(doc);
	edits = yyjson_obj_get(root, "edits");
	if (edits == NULL || !yyjson_is_arr(edits) || yyjson_arr_size(edits) != 1) {
		yyjson_doc_free(doc);
		return tau_agent_tool_result_set_error(result, "edits missing", 12, err);
	}
	yyjson_doc_free(doc);
	rc = tau_agent_tool_result_set_text(result, "edited", 6, err);
	return rc;
}

static int blocked_execute(tau_agent *agent, const tau_agent_tool_call *call,
						   tau_agent_tool_result *result, void *userdata, tau_err *err) {
	script_ctx *script = (script_ctx *)userdata;

	(void)agent;
	(void)call;
	script->execute_count++;
	return tau_agent_tool_result_set_text(result, "blocked ran", 11, err);
}

static void before_hook(tau_agent *agent, tau_agent_tool_call *call, const char *args_json,
						tau_agent_before_tool_decision *decision, void *userdata) {
	script_ctx *script = (script_ctx *)userdata;

	(void)args_json;
	script->before_count++;
	if (strcmp(call->name, "blocked") == 0) {
		decision->block = true;
		decision->reason = "denied";
	}
	(void)agent;
}

static void after_hook(tau_agent *agent, const tau_agent_tool_call *call,
					   tau_agent_tool_result *result, void *userdata) {
	script_ctx *script = (script_ctx *)userdata;
	tau_err err;

	(void)agent;
	script->after_count++;
	if (strcmp(call->name, "echo") == 0 && strstr(call->arguments_json, "ok") != NULL) {
		TAU_CHECK_INT_EQ(tau_agent_tool_result_set_text(result, "overridden", 10, &err), TAU_OK);
	}
}

static void abort_hook(tau_agent *agent, tau_agent_tool_call *call, const char *args_json,
					   tau_agent_before_tool_decision *decision, void *userdata) {
	script_ctx *script = (script_ctx *)userdata;

	(void)call;
	(void)args_json;
	(void)decision;
	script->before_count++;
	tau_agent_abort(agent);
}

static int prepare_request_hook(tau_agent *agent, tau_ai_request *request, void *userdata,
								tau_err *err) {
	script_ctx *script = (script_ctx *)userdata;

	(void)agent;
	(void)err;
	script->prepare_request_count++;
	request->model = "override-model";
	request->system_prompt = "override-system";
	request->thinking_level = "high";
	request->max_tokens = 321;
	return TAU_OK;
}

static int prepare_next_turn_hook(tau_agent *agent, const tau_ai_message *assistant,
								  const tau_ai_message *tool_results,
								  size_t tool_result_len,
								  tau_agent_next_turn_update *update, void *userdata,
								  tau_err *err) {
	script_ctx *script = (script_ctx *)userdata;

	(void)agent;
	(void)err;
	script->prepare_next_count++;
	script->next_tool_results = tool_result_len;
	if (assistant != NULL) {
		script->next_stop = assistant->stop_reason;
	}
	(void)tool_results;
	update->messages = &script->next_message;
	update->message_len = 1;
	update->model = script->next_model;
	update->thinking_level = "medium";
	return TAU_OK;
}

static int prepare_next_tools_hook(tau_agent *agent, const tau_ai_message *assistant,
								   const tau_ai_message *tool_results,
								   size_t tool_result_len,
								   tau_agent_next_turn_update *update, void *userdata,
								   tau_err *err) {
	script_ctx *script = (script_ctx *)userdata;

	(void)agent;
	(void)assistant;
	(void)tool_results;
	(void)tool_result_len;
	(void)err;
	script->prepare_next_count++;
	if (script->prepare_next_count == 1) {
		update->replace_tools = true;
		update->tools = script->next_tools;
		update->tool_len = script->next_tool_len;
	}
	return TAU_OK;
}

static int prepare_context_hook(tau_agent *agent, const tau_ai_message *assistant,
								const tau_ai_message *tool_results, size_t tool_result_len,
								tau_agent_next_turn_update *update, void *userdata,
								tau_err *err) {
	script_ctx *script = (script_ctx *)userdata;

	(void)agent;
	(void)assistant;
	(void)tool_results;
	(void)tool_result_len;
	(void)err;
	script->prepare_next_count++;
	if (script->prepare_next_count == 1) {
		update->replace_context = true;
		update->context_messages = &script->next_context_message;
		update->context_message_len = 1;
		update->messages = &script->next_message;
		update->message_len = 1;
	}
	return TAU_OK;
}

static tau_agent_turn_action end_turn(tau_agent *agent, const tau_ai_message *assistant,
									  const tau_ai_message *tool_results,
									  size_t tool_result_len, void *userdata) {
	(void)agent;
	(void)assistant;
	(void)tool_results;
	(void)tool_result_len;
	(void)userdata;
	return TAU_AGENT_TURN_END;
}

static tau_agent_turn_action continue_once(tau_agent *agent, const tau_ai_message *assistant,
										   const tau_ai_message *tool_results,
										   size_t tool_result_len, void *userdata) {
	agent_ctx *rec = (agent_ctx *)userdata;

	(void)agent;
	(void)assistant;
	(void)tool_results;
	(void)tool_result_len;
	rec->finish_calls++;
	return rec->finish_calls == 1 ? TAU_AGENT_TURN_CONTINUE : TAU_AGENT_TURN_DEFAULT;
}

static tau_agent_turn_action finish_record(tau_agent *agent, const tau_ai_message *assistant,
										   const tau_ai_message *tool_results,
										   size_t tool_result_len, void *userdata) {
	agent_ctx *rec = (agent_ctx *)userdata;

	(void)assistant;
	(void)tool_results;
	if (rec->finish_calls++ == 0) {
		size_t count = tau_agent_message_count(agent);
		const tau_ai_message *messages = tau_agent_messages(agent);

		rec->finish_tool_results = tool_result_len;
		rec->finish_message_end_count = rec->message_end_count;
		rec->finish_turn_end_count = rec->turn_end_count;
		rec->finish_last_role =
			count != 0 ? messages[count - 1].role : TAU_AI_ROLE_SYSTEM;
	}
	return TAU_AGENT_TURN_DEFAULT;
}

static int prepare_next_steer(tau_agent *agent, const tau_ai_message *assistant,
							  const tau_ai_message *tool_results, size_t tool_result_len,
							  tau_agent_next_turn_update *update, void *userdata,
							  tau_err *err) {
	next_steer_ctx *ctx = (next_steer_ctx *)userdata;

	(void)assistant;
	(void)tool_results;
	(void)tool_result_len;
	(void)update;
	ctx->calls++;
	if (ctx->calls == 1) {
		return tau_agent_steer(agent, &ctx->steering, err);
	}
	return TAU_OK;
}

static void test_faux_text(void) {
	tau_ai_faux faux;
	tau_ai_provider provider;
	tau_agent_config config;
	tau_agent *agent;
	agent_ctx rec;
	tau_err err;
	const tau_ai_message *messages;

	memset(&rec, 0, sizeof(rec));
	memset(&config, 0, sizeof(config));
	tau_ai_faux_init(&faux);
	TAU_CHECK_INT_EQ(tau_ai_faux_set_text(&faux, "hello", 5, &err), TAU_OK);
	faux.chunk_size = 5;
	provider = tau_ai_provider_faux(&faux);
	config.provider = &provider;
	config.model = "faux/faux";
	config.on_event = record;
	config.event_ctx = &rec;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "hi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(rec.type_count, 11);
	TAU_CHECK_INT_EQ(rec.types[0], TAU_AGENT_EVENT_START);
	TAU_CHECK_INT_EQ(rec.types[1], TAU_AGENT_EVENT_TURN_START);
	TAU_CHECK_INT_EQ(rec.types[2], TAU_AGENT_EVENT_MESSAGE_START);
	TAU_CHECK_INT_EQ(rec.roles[2], TAU_AI_ROLE_USER);
	TAU_CHECK_INT_EQ(rec.types[4], TAU_AGENT_EVENT_MESSAGE_START);
	TAU_CHECK_INT_EQ(rec.roles[4], TAU_AI_ROLE_ASSISTANT);
	TAU_CHECK_INT_EQ(rec.types[5], TAU_AGENT_EVENT_MESSAGE_UPDATE);
	TAU_CHECK_INT_EQ(rec.ai_types[0], TAU_AI_EVENT_TEXT_START);
	TAU_CHECK_INT_EQ(rec.types[8], TAU_AGENT_EVENT_MESSAGE_END);
	TAU_CHECK_INT_EQ(rec.types[9], TAU_AGENT_EVENT_TURN_END);
	TAU_CHECK_INT_EQ(rec.types[10], TAU_AGENT_EVENT_END);
	TAU_CHECK_INT_EQ(rec.turn_start_count, 1);
	TAU_CHECK_INT_EQ(rec.message_start_count, 2);
	TAU_CHECK_INT_EQ(rec.message_end_count, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 2);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[0].content[0].text, "hi");
	TAU_CHECK_STR_EQ(messages[1].content[0].text, "hello");
	TAU_CHECK_INT_EQ(messages[1].stop_reason, TAU_AI_STOP_STOP);
	TAU_CHECK_STR_EQ(messages[1].provider, "faux");
	TAU_CHECK_INT_EQ(tau_agent_error(agent)->code, TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_continue(agent, &err), TAU_ERR_STATE);
	tau_agent_free(agent);
	tau_ai_faux_free(&faux);
}

static void test_invalid_tool_config(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent_config config;
	tau_agent_tool tool;
	tau_err err;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	memset(&tool, 0, sizeof(tool));
	tool.name = "bad";
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = &tool;
	config.tool_len = 1;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	TAU_CHECK(tau_agent_new(&config, &err) == NULL);
	TAU_CHECK_INT_EQ(err.code, TAU_ERR_INVALID);
	tool.execute = echo_execute;
	tool.name = "";
	TAU_CHECK(tau_agent_new(&config, &err) == NULL);
	TAU_CHECK_INT_EQ(err.code, TAU_ERR_INVALID);
}

static void test_tool_then_text(void) {
	script_ctx script;
	tau_agent_tool tools[1];
	agent_ctx rec;
	tau_agent *agent;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TOOL_THEN_TEXT;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	agent = make_agent(&script, &rec, tools, 1, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 2);
	TAU_CHECK_INT_EQ(script.execute_count, 1);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	messages = tau_agent_messages(agent);
	TAU_CHECK_INT_EQ(messages[1].role, TAU_AI_ROLE_ASSISTANT);
	TAU_CHECK_INT_EQ(messages[1].stop_reason, TAU_AI_STOP_TOOL_USE);
	TAU_CHECK_INT_EQ(messages[1].content[0].type, TAU_AI_CONTENT_TOOL_CALL);
	TAU_CHECK_STR_EQ(messages[1].content[0].tool_name, "echo");
	TAU_CHECK_INT_EQ(messages[2].role, TAU_AI_ROLE_TOOL_RESULT);
	TAU_CHECK_INT_EQ(messages[2].content[0].type, TAU_AI_CONTENT_TOOL_RESULT);
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "echo:hi");
	TAU_CHECK_INT_EQ(messages[2].content[0].is_error, false);
	TAU_CHECK_INT_EQ(messages[3].role, TAU_AI_ROLE_ASSISTANT);
	TAU_CHECK_STR_EQ(messages[3].content[0].text, "done");
	TAU_CHECK_INT_EQ(rec.tool_start_count, 1);
	TAU_CHECK_INT_EQ(rec.tool_end_count, 1);
	TAU_CHECK_INT_EQ(rec.tool_update_count, 1);
	TAU_CHECK_STR_EQ(rec.tool_text[0], "echo:hi");
	TAU_CHECK_INT_EQ(rec.tool_error[0], false);
	TAU_CHECK_INT_EQ(rec.turn_start_count, 2);
	TAU_CHECK_INT_EQ(rec.turn_end_count, 2);
	TAU_CHECK_INT_EQ(rec.message_start_count, 4);
	TAU_CHECK_INT_EQ(rec.message_end_count, 4);
	tau_agent_free(agent);
}

static void test_prepare_tool_arguments(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent_tool tools[1];
	tau_agent *agent;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_EDIT_TOOL;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"edit", "Edit text",
		"{\"type\":\"object\",\"properties\":{\"edits\":{\"type\":\"array\"}},"
		"\"required\":[\"edits\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, edit_execute, &script, prepare_edit_arguments, NULL, NULL};
	agent = make_agent(&script, &rec, tools, 1, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "edit", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.execute_count, 1);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "edited");
	tau_agent_free(agent);
}

static void test_before_tool_call_mutates_args(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent_tool tools[1];
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TOOL_THEN_TEXT;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, raw_execute, &script, NULL, NULL, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.tool_mode = TAU_AGENT_TOOL_SEQUENTIAL;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.before_tool_call = mutate_before_hook;
	config.before_tool_ctx = &script;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.before_count, 1);
	TAU_CHECK_INT_EQ(script.execute_count, 1);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "mutated");
	tau_agent_free(agent);
}

static void test_length_truncated_tool(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent_tool tools[1];
	tau_agent *agent;
	tau_err err;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_LENGTH_TOOL;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	agent = make_agent(&script, &rec, tools, 1, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.execute_count, 0);
	TAU_CHECK_INT_EQ(script.calls, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	TAU_CHECK_INT_EQ(rec.tool_end_count, 1);
	TAU_CHECK_INT_EQ(rec.tool_error[0], true);
	TAU_CHECK(strstr(rec.tool_text[0], "output token limit") != NULL);
	TAU_CHECK_INT_EQ(rec.last_stop, TAU_AI_STOP_STOP);
	tau_agent_free(agent);
}

static void test_terminate_all_tool_batch(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent_tool tools[1];
	tau_agent *agent;
	tau_err err;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TWO_TOOLS;
	script.second_text = "done";
	script.terminate_all = true;
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	agent = make_agent(&script, &rec, tools, 1, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.execute_count, 2);
	TAU_CHECK_INT_EQ(script.calls, 1);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	TAU_CHECK_INT_EQ(rec.turn_end_count, 1);
	tau_agent_free(agent);
}

static void test_mixed_terminate_tool_batch(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent_tool tools[1];
	tau_agent *agent;
	tau_err err;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TWO_TOOLS;
	script.second_text = "done";
	script.terminate_first = true;
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	agent = make_agent(&script, &rec, tools, 1, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.execute_count, 2);
	TAU_CHECK_INT_EQ(script.calls, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 5);
	TAU_CHECK_INT_EQ(rec.turn_end_count, 2);
	TAU_CHECK_INT_EQ(rec.last_stop, TAU_AI_STOP_STOP);
	tau_agent_free(agent);
}

static void test_structured_tool_result(void) {
	static const unsigned char image[] = {0x01, 0x02, 0x03};
	script_ctx script;
	agent_ctx rec;
	tau_agent_tool tools[1];
	tau_agent *agent;
	tau_err err;
	const tau_ai_message *messages;
	const tau_ai_content *content;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TOOL_THEN_TEXT;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, image_execute, &script, NULL, NULL, NULL};
	agent = make_agent(&script, &rec, tools, 1, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.execute_count, 1);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	messages = tau_agent_messages(agent);
	TAU_CHECK_INT_EQ(messages[2].role, TAU_AI_ROLE_TOOL_RESULT);
	TAU_CHECK_INT_EQ(messages[2].content_len, 1);
	content = &messages[2].content[0];
	TAU_CHECK_INT_EQ(content->type, TAU_AI_CONTENT_TOOL_RESULT);
	TAU_CHECK_INT_EQ(content->part_len, 2);
	TAU_CHECK_INT_EQ(content->parts[0].type, TAU_AI_CONTENT_TEXT);
	TAU_CHECK_STR_EQ(content->parts[0].text, "caption");
	TAU_CHECK_INT_EQ(content->parts[1].type, TAU_AI_CONTENT_IMAGE);
	TAU_CHECK_STR_EQ(content->parts[1].mime_type, "image/png");
	TAU_CHECK_MEM_EQ(content->parts[1].data, image, sizeof(image));
	tau_agent_free(agent);
}

static void test_steering(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent *agent;
	tau_err err;
	tau_ai_message steering;
	tau_ai_message steering2;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TEXT;
	script.first_text = "answer";
	agent = make_agent(&script, &rec, NULL, 0, &err);
	TAU_CHECK(agent != NULL);
	init_message(&steering, TAU_AI_ROLE_USER, "steer");
	init_message(&steering2, TAU_AI_ROLE_USER, "steer2");
	TAU_CHECK_INT_EQ(tau_agent_steer(agent, &steering, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_steer(agent, &steering2, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "hi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 1);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[0].content[0].text, "hi");
	TAU_CHECK_STR_EQ(messages[1].content[0].text, "steer");
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "steer2");
	TAU_CHECK_STR_EQ(messages[3].content[0].text, "answer");
	TAU_CHECK_INT_EQ(rec.types[4], TAU_AGENT_EVENT_MESSAGE_START);
	TAU_CHECK_INT_EQ(rec.roles[4], TAU_AI_ROLE_USER);
	TAU_CHECK_INT_EQ(rec.types[6], TAU_AGENT_EVENT_MESSAGE_START);
	TAU_CHECK_INT_EQ(rec.roles[6], TAU_AI_ROLE_USER);
	TAU_CHECK_INT_EQ(rec.types[8], TAU_AGENT_EVENT_MESSAGE_START);
	TAU_CHECK_INT_EQ(rec.roles[8], TAU_AI_ROLE_ASSISTANT);
	TAU_CHECK_INT_EQ(rec.turn_start_count, 1);
	tau_ai_message_free(&steering);
	tau_ai_message_free(&steering2);
	tau_agent_free(agent);
}

static void test_follow_up(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent *agent;
	tau_err err;
	tau_ai_message follow;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TEXT;
	script.first_text = "one";
	script.second_text = "two";
	agent = make_agent(&script, &rec, NULL, 0, &err);
	TAU_CHECK(agent != NULL);
	init_message(&follow, TAU_AI_ROLE_USER, "follow");
	TAU_CHECK_INT_EQ(tau_agent_follow_up(agent, &follow, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "hi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[0].content[0].text, "hi");
	TAU_CHECK_STR_EQ(messages[1].content[0].text, "one");
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "follow");
	TAU_CHECK_STR_EQ(messages[3].content[0].text, "two");
	TAU_CHECK_INT_EQ(rec.turn_start_count, 2);
	TAU_CHECK_INT_EQ(rec.turn_end_count, 2);
	tau_ai_message_free(&follow);
	tau_agent_free(agent);
}

static void test_clear_queues(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent *agent;
	tau_err err;
	tau_ai_message steer;
	tau_ai_message follow;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TEXT;
	script.first_text = "answer";
	agent = make_agent(&script, &rec, NULL, 0, &err);
	TAU_CHECK(agent != NULL);
	init_message(&steer, TAU_AI_ROLE_USER, "steer");
	init_message(&follow, TAU_AI_ROLE_USER, "follow");
	TAU_CHECK_INT_EQ(tau_agent_steer(agent, &steer, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_follow_up(agent, &follow, &err), TAU_OK);
	tau_agent_clear_queues(agent);
	tau_agent_clear_queues(NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "hi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 1);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 2);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[0].content[0].text, "hi");
	TAU_CHECK_STR_EQ(messages[1].content[0].text, "answer");
	tau_ai_message_free(&steer);
	tau_ai_message_free(&follow);
	tau_agent_free(agent);
}

static void test_queue_one_at_a_time(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent *agent;
	tau_err err;
	tau_ai_message one;
	tau_ai_message two;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TEXT;
	script.first_text = "first";
	script.second_text = "second";
	{
		tau_agent_config config;
		memset(&config, 0, sizeof(config));
		config.model = "script-model";
		config.stream = script_stream;
		config.stream_userdata = &script;
		config.on_event = record;
		config.event_ctx = &rec;
		agent = tau_agent_new(&config, &err);
	}
	TAU_CHECK(agent != NULL);
	init_message(&one, TAU_AI_ROLE_USER, "s1");
	init_message(&two, TAU_AI_ROLE_USER, "s2");
	TAU_CHECK_INT_EQ(tau_agent_steer(agent, &one, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_steer(agent, &two, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "hi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 5);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[0].content[0].text, "hi");
	TAU_CHECK_STR_EQ(messages[1].content[0].text, "s1");
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "first");
	TAU_CHECK_STR_EQ(messages[3].content[0].text, "s2");
	TAU_CHECK_STR_EQ(messages[4].content[0].text, "second");
	TAU_CHECK_INT_EQ(rec.turn_start_count, 2);
	tau_ai_message_free(&one);
	tau_ai_message_free(&two);
	tau_agent_free(agent);
}

static void test_continue_with_queued_steering(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent *agent;
	tau_err err;
	tau_ai_message steering;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TEXT;
	script.first_text = "one";
	script.second_text = "two";
	agent = make_agent(&script, &rec, NULL, 0, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "hi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 1);
	init_message(&steering, TAU_AI_ROLE_USER, "steer");
	TAU_CHECK_INT_EQ(tau_agent_steer(agent, &steering, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_continue(agent, &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[0].content[0].text, "hi");
	TAU_CHECK_STR_EQ(messages[1].content[0].text, "one");
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "steer");
	TAU_CHECK_STR_EQ(messages[3].content[0].text, "two");
	TAU_CHECK_INT_EQ(rec.turn_start_count, 2);
	TAU_CHECK_INT_EQ(rec.turn_end_count, 2);
	tau_ai_message_free(&steering);
	tau_agent_free(agent);
}

typedef struct async_tool_ctx async_tool_ctx;

typedef struct {
	async_tool_ctx *ctx;
	tau_agent_tool_job *job;
	tau_agent_tool_result *result;
	tau_thread *thread;
	int index;
} async_tool_item;

struct async_tool_ctx {
	tau_mutex *mutex;
	tau_cond *cond;
	async_tool_item items[2];
	int next;
	int started;
	int completed;
	bool overlap;
	bool timeout;
};

static void *async_tool_worker(void *arg) {
	async_tool_item *item = (async_tool_item *)arg;
	async_tool_ctx *ctx = item->ctx;
	tau_err err;
	char text[32];

	tau_mutex_lock(ctx->mutex);
	while (ctx->started < 2 && !ctx->timeout) {
		tau_err_clear(&err);
		if (tau_cond_timedwait(ctx->cond, ctx->mutex, 2000u, &err) == TAU_ERR_TIMEOUT) {
			ctx->timeout = true;
			break;
		}
	}
	if (ctx->started >= 2) {
		ctx->overlap = true;
	}
	tau_mutex_unlock(ctx->mutex);

	(void)snprintf(text, sizeof(text), "async:%d", item->index);
	tau_err_clear(&err);
	(void)tau_agent_tool_result_set_text(item->result, text, strlen(text), &err);
	(void)tau_agent_tool_job_complete(item->job);

	tau_mutex_lock(ctx->mutex);
	ctx->completed++;
	tau_cond_signal(ctx->cond);
	tau_mutex_unlock(ctx->mutex);
	return NULL;
}

static int async_tool_start(tau_agent *agent, const tau_agent_tool_call *call,
							tau_agent_tool_result *result, tau_agent_tool_job *job,
							void *userdata, tau_err *err) {
	async_tool_ctx *ctx = (async_tool_ctx *)userdata;
	async_tool_item *item;

	(void)agent;
	(void)call;
	tau_mutex_lock(ctx->mutex);
	if (ctx->next >= 2) {
		tau_mutex_unlock(ctx->mutex);
		tau_err_set(err, TAU_ERR_STATE, "test", "too many async tool calls");
		return TAU_ERR_STATE;
	}
	item = &ctx->items[ctx->next++];
	item->ctx = ctx;
	item->job = job;
	item->result = result;
	item->index = ctx->started++;
	tau_cond_signal(ctx->cond);
	tau_mutex_unlock(ctx->mutex);
	return tau_thread_start(&item->thread, async_tool_worker, item, err);
}

static int async_tool_start_sync(tau_agent *agent, const tau_agent_tool_call *call,
								 tau_agent_tool_result *result, tau_agent_tool_job *job,
								 void *userdata, tau_err *err) {
	(void)agent;
	(void)call;
	(void)userdata;
	(void)tau_agent_tool_result_set_text(result, "async-sync", 10, err);
	(void)tau_agent_tool_job_complete(job);
	return TAU_OK;
}

static void test_async_tool_sequential(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent_tool tools[1];
	tau_agent_config config;
	tau_agent *agent;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TOOL_THEN_TEXT;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"echo", "Async echo",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, NULL, NULL, NULL, async_tool_start_sync, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.tool_mode = TAU_AGENT_TOOL_SEQUENTIAL;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "async-sync");
	TAU_CHECK_INT_EQ(rec.tool_start_count, 1);
	TAU_CHECK_INT_EQ(rec.tool_end_count, 1);
	TAU_CHECK_STR_EQ(rec.tool_events, "SE");
	tau_agent_free(agent);
}

static void test_async_tools_overlap(void) {
	script_ctx script;
	agent_ctx rec;
	async_tool_ctx actx;
	tau_agent_tool tools[1];
	tau_agent_config config;
	tau_agent *agent;
	tau_err err;
	const tau_ai_message *messages;
	int i;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	memset(&actx, 0, sizeof(actx));
	script.mode = SCRIPT_TWO_TOOLS;
	script.second_text = "done";
	tau_mutex_init(&actx.mutex, &err);
	tau_cond_init(&actx.cond, &err);
	tools[0] = (tau_agent_tool){
		"echo", "Async echo",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_PARALLEL, NULL, &actx, NULL, async_tool_start, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.tool_mode = TAU_AGENT_TOOL_PARALLEL;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	for (i = 0; i < actx.next; i++) {
		tau_err_clear(&err);
		TAU_CHECK_INT_EQ(tau_thread_join(actx.items[i].thread, &err), TAU_OK);
	}
	TAU_CHECK(actx.overlap);
	TAU_CHECK(!actx.timeout);
	TAU_CHECK_INT_EQ(actx.completed, 2);
	TAU_CHECK_INT_EQ(script.calls, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 5);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "async:0");
	TAU_CHECK_STR_EQ(messages[3].content[0].text, "async:1");
	TAU_CHECK_STR_EQ(messages[4].content[0].text, "done");
	TAU_CHECK_INT_EQ(rec.tool_start_count, 2);
	TAU_CHECK_INT_EQ(rec.tool_end_count, 2);
	TAU_CHECK_STR_EQ(rec.tool_events, "SSEE");
	tau_agent_free(agent);
	tau_mutex_free(actx.mutex);
	tau_cond_free(actx.cond);
}

static void test_parallel_tool_events(void) {
	script_ctx script;
	tau_agent_tool tools[1];
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_PARALLEL_TOOLS;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_PARALLEL, echo_execute, &script, NULL, NULL, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.tool_mode = TAU_AGENT_TOOL_PARALLEL;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 2);
	TAU_CHECK_INT_EQ(script.execute_count, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 6);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "echo:a");
	TAU_CHECK_STR_EQ(messages[3].content[0].text, "Tool missing not found");
	TAU_CHECK_INT_EQ(messages[3].content[0].is_error, true);
	TAU_CHECK_STR_EQ(messages[4].content[0].text, "echo:b");
	TAU_CHECK_STR_EQ(messages[5].content[0].text, "done");
	TAU_CHECK_INT_EQ(rec.tool_start_count, 3);
	TAU_CHECK_INT_EQ(rec.tool_end_count, 3);
	TAU_CHECK_INT_EQ(rec.tool_update_count, 2);
	TAU_CHECK_STR_EQ(rec.tool_events, "SSESEE");
	TAU_CHECK_STR_EQ(rec.tool_text[0], "Tool missing not found");
	TAU_CHECK_INT_EQ(rec.tool_error[0], true);
	TAU_CHECK_STR_EQ(rec.tool_text[1], "echo:a");
	TAU_CHECK_INT_EQ(rec.tool_error[1], false);
	TAU_CHECK_STR_EQ(rec.tool_text[2], "echo:b");
	TAU_CHECK_INT_EQ(rec.turn_start_count, 2);
	tau_agent_free(agent);
}

static void test_tool_execution_mode_forces_sequential(void) {
	script_ctx script;
	tau_agent_tool tools[1];
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_PARALLEL_TOOLS;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_SEQUENTIAL, echo_execute, &script, NULL, NULL, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.tool_mode = TAU_AGENT_TOOL_PARALLEL;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.execute_count, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 6);
	TAU_CHECK_INT_EQ(rec.tool_start_count, 3);
	TAU_CHECK_INT_EQ(rec.tool_end_count, 3);
	TAU_CHECK_STR_EQ(rec.tool_events, "SESESE");
	tau_agent_free(agent);
}

static void test_transform_context(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent_config config;
	tau_agent *agent;
	tau_err err;
	int calls = 0;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TEXT;
	script.first_text = "answer";
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.transform_context = keep_last_context;
	config.transform_context_ctx = &calls;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "one", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "two", &err), TAU_OK);
	TAU_CHECK_INT_EQ(calls, 2);
	TAU_CHECK_INT_EQ(script.request_log_count, 2);
	TAU_CHECK_INT_EQ(script.request_message_count[0], 1);
	TAU_CHECK_INT_EQ(script.request_message_count[1], 1);
	TAU_CHECK_STR_EQ(script.request_last_text[1], "two");
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	tau_agent_free(agent);
}

static void test_prepare_request(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TEXT;
	script.first_text = "reply";
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.system_prompt = "base-system";
	config.max_tokens = 10;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.prepare_request = prepare_request_hook;
	config.prepare_request_ctx = &script;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "hi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 1);
	TAU_CHECK_INT_EQ(script.prepare_request_count, 1);
	TAU_CHECK_STR_EQ(script.last_model, "override-model");
	TAU_CHECK_STR_EQ(script.last_system, "override-system");
	TAU_CHECK_STR_EQ(script.last_thinking, "high");
	TAU_CHECK_INT_EQ(script.last_max_tokens, 321);
	tau_agent_free(agent);
}

static void test_prepare_next_turn(void) {
	script_ctx script;
	tau_agent_tool tools[1];
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TOOL_THEN_TEXT;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.thinking_level = "low";
	config.tools = tools;
	config.tool_len = 1;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.prepare_next_turn = prepare_next_turn_hook;
	config.prepare_next_turn_ctx = &script;
	script.next_model = "next-model";
	init_message(&script.next_message, TAU_AI_ROLE_USER, "prepared");
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.prepare_next_count, 1);
	TAU_CHECK_INT_EQ(script.next_tool_results, 1);
	TAU_CHECK_INT_EQ(script.next_stop, TAU_AI_STOP_TOOL_USE);
	TAU_CHECK_INT_EQ(script.request_log_count, 2);
	TAU_CHECK_STR_EQ(script.request_models[0], "script-model");
	TAU_CHECK_STR_EQ(script.request_models[1], "next-model");
	TAU_CHECK_STR_EQ(script.request_thinking[0], "low");
	TAU_CHECK_STR_EQ(script.request_thinking[1], "medium");
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 5);
	messages = tau_agent_messages(agent);
	TAU_CHECK_INT_EQ(messages[3].role, TAU_AI_ROLE_USER);
	TAU_CHECK_STR_EQ(messages[3].content[0].text, "prepared");
	TAU_CHECK_STR_EQ(messages[4].content[0].text, "done");
	TAU_CHECK_INT_EQ(rec.turn_start_count, 2);
	TAU_CHECK_INT_EQ(rec.message_start_count, 5);
	TAU_CHECK_INT_EQ(rec.turn_end_count, 2);
	TAU_CHECK_INT_EQ(rec.last_stop, TAU_AI_STOP_STOP);
	tau_ai_message_free(&script.next_message);
	tau_agent_free(agent);
}

static void test_prepare_next_turn_rejects_empty_model(void) {
	script_ctx script;
	tau_agent_tool tools[1];
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TOOL_THEN_TEXT;
	script.second_text = "done";
	script.next_model = "";
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.prepare_next_turn = prepare_next_turn_hook;
	config.prepare_next_turn_ctx = &script;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(script.calls, 1);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 3);
	TAU_CHECK_INT_EQ(tau_agent_is_streaming(agent), false);
	tau_agent_free(agent);
}

static void test_prepare_next_turn_replaces_tools(void) {
	script_ctx script;
	tau_agent_tool tools[1];
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_REPLACEMENT_TOOLS;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	script.next_tools[0] = (tau_agent_tool){
		"echo2", "Echo text 2",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	script.next_tool_len = 1;
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.prepare_next_turn = prepare_next_tools_hook;
	config.prepare_next_turn_ctx = &script;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 3);
	TAU_CHECK_INT_EQ(script.execute_count, 2);
	TAU_CHECK_INT_EQ(script.prepare_next_count, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 6);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "echo:first");
	TAU_CHECK_STR_EQ(messages[4].content[0].text, "echo:second");
	TAU_CHECK_STR_EQ(messages[5].content[0].text, "done");
	TAU_CHECK_INT_EQ(tau_agent_config_get(agent)->tool_len, 1);
	TAU_CHECK_STR_EQ(tau_agent_config_get(agent)->tools[0].name, "echo2");
	tau_agent_free(agent);
}

static void test_prepare_next_turn_replaces_context(void) {
	script_ctx script;
	tau_agent_tool tools[1];
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TOOL_THEN_TEXT;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	init_message(&script.next_context_message, TAU_AI_ROLE_USER, "canonical");
	init_message(&script.next_message, TAU_AI_ROLE_USER, "prepared");
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.prepare_next_turn = prepare_context_hook;
	config.prepare_next_turn_ctx = &script;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 2);
	TAU_CHECK_INT_EQ(script.execute_count, 1);
	TAU_CHECK_INT_EQ(script.prepare_next_count, 1);
	TAU_CHECK_INT_EQ(script.request_log_count, 2);
	TAU_CHECK_INT_EQ(script.request_message_count[0], 1);
	TAU_CHECK_STR_EQ(script.request_first_text[0], "go");
	TAU_CHECK_STR_EQ(script.request_last_text[0], "go");
	TAU_CHECK_INT_EQ(script.request_message_count[1], 2);
	TAU_CHECK_STR_EQ(script.request_first_text[1], "canonical");
	TAU_CHECK_STR_EQ(script.request_last_text[1], "prepared");
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 5);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[3].content[0].text, "prepared");
	TAU_CHECK_STR_EQ(messages[4].content[0].text, "done");
	tau_ai_message_free(&script.next_context_message);
	tau_ai_message_free(&script.next_message);
	tau_agent_free(agent);
}

static void test_tool_failures_and_hooks(void) {
	script_ctx script;
	tau_agent_tool tools[2];
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_MULTI_TOOL;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	tools[1] = (tau_agent_tool){
		"blocked", "Blocked tool",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, blocked_execute, &script, NULL, NULL, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 2;
	config.tool_mode = TAU_AGENT_TOOL_SEQUENTIAL;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.before_tool_call = before_hook;
	config.before_tool_ctx = &script;
	config.after_tool_call = after_hook;
	config.after_tool_ctx = &script;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 2);
	TAU_CHECK_INT_EQ(script.execute_count, 1);
	TAU_CHECK_INT_EQ(script.before_count, 2);
	TAU_CHECK_INT_EQ(script.after_count, 1);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 7);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "Tool missing not found");
	TAU_CHECK_INT_EQ(messages[2].content[0].is_error, true);
	TAU_CHECK(strstr(messages[3].content[0].text, "missing required argument") != NULL);
	TAU_CHECK_INT_EQ(messages[3].content[0].is_error, true);
	TAU_CHECK_STR_EQ(messages[4].content[0].text, "denied");
	TAU_CHECK_INT_EQ(messages[4].content[0].is_error, true);
	TAU_CHECK_STR_EQ(messages[5].content[0].text, "overridden");
	TAU_CHECK_INT_EQ(messages[5].content[0].is_error, false);
	TAU_CHECK_STR_EQ(messages[6].content[0].text, "done");
	TAU_CHECK_INT_EQ(rec.tool_end_count, 4);
	TAU_CHECK_INT_EQ(rec.tool_error[0], true);
	TAU_CHECK_INT_EQ(rec.tool_error[1], true);
	TAU_CHECK_INT_EQ(rec.tool_error[2], true);
	TAU_CHECK_INT_EQ(rec.tool_error[3], false);
	TAU_CHECK_STR_EQ(rec.tool_text[3], "overridden");
	tau_agent_free(agent);
}

static void test_request_cancellation(void) {
	cancel_ctx cancel;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;
	const tau_ai_message *messages;

	memset(&cancel, 0, sizeof(cancel));
	config = (tau_agent_config){0};
	config.model = "cancel-model";
	config.stream = cancel_stream;
	config.stream_userdata = &cancel;
	config.on_event = cancel_record;
	config.event_ctx = &cancel;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	cancel.agent = agent;
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK(cancel.abort_observed);
	TAU_CHECK_INT_EQ(cancel.message_starts, 2);
	TAU_CHECK_INT_EQ(cancel.message_ends, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 2);
	messages = tau_agent_messages(agent);
	TAU_CHECK_INT_EQ(messages[0].role, TAU_AI_ROLE_USER);
	TAU_CHECK_INT_EQ(messages[1].role, TAU_AI_ROLE_ASSISTANT);
	TAU_CHECK_INT_EQ(messages[1].stop_reason, TAU_AI_STOP_ABORTED);
	TAU_CHECK_STR_EQ(messages[1].error_message, "Operation aborted");
	TAU_CHECK_INT_EQ(tau_agent_aborted(agent), true);
	tau_agent_free(agent);
}

static void test_abort_before_tool(void) {
	script_ctx script;
	tau_agent_tool tools[1];
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TOOL_THEN_TEXT;
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.tool_mode = TAU_AGENT_TOOL_SEQUENTIAL;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.before_tool_call = abort_hook;
	config.before_tool_ctx = &script;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 1);
	TAU_CHECK_INT_EQ(script.execute_count, 0);
	TAU_CHECK_INT_EQ(tau_agent_aborted(agent), true);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 3);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "Operation aborted");
	TAU_CHECK_INT_EQ(messages[2].content[0].is_error, true);
	TAU_CHECK_INT_EQ(rec.turn_end_count, 1);
	tau_agent_free(agent);
}


static void test_abort_keeps_tool_pairing(void) {
	script_ctx script;
	tau_agent_tool tools[1];
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TWO_TOOLS;
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.tool_mode = TAU_AGENT_TOOL_SEQUENTIAL;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.before_tool_call = abort_hook;
	config.before_tool_ctx = &script;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 1);
	TAU_CHECK_INT_EQ(script.execute_count, 0);
	TAU_CHECK_INT_EQ(tau_agent_aborted(agent), true);
	/* The second tool call must still get a result so the next request keeps
	 * every tool_use paired with a tool_result. */
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	messages = tau_agent_messages(agent);
	TAU_CHECK_INT_EQ(messages[2].role, TAU_AI_ROLE_TOOL_RESULT);
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "Operation aborted");
	TAU_CHECK_INT_EQ(messages[2].content[0].is_error, true);
	TAU_CHECK_INT_EQ(messages[3].role, TAU_AI_ROLE_TOOL_RESULT);
	TAU_CHECK_STR_EQ(messages[3].content[0].text, "Operation aborted");
	TAU_CHECK_INT_EQ(messages[3].content[0].is_error, true);
	TAU_CHECK_INT_EQ(rec.turn_end_count, 1);
	tau_agent_free(agent);
}


static void test_abort_keeps_tool_pairing_parallel(void) {
	script_ctx script;
	tau_agent_tool tools[1];
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_PARALLEL_TOOLS;
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.tool_mode = TAU_AGENT_TOOL_PARALLEL;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.before_tool_call = abort_hook;
	config.before_tool_ctx = &script;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 1);
	TAU_CHECK_INT_EQ(script.execute_count, 0);
	TAU_CHECK_INT_EQ(tau_agent_aborted(agent), true);
	/* SCRIPT_PARALLEL_TOOLS emits three calls (echo, missing, echo). */
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 5);
	messages = tau_agent_messages(agent);
	TAU_CHECK_INT_EQ(messages[2].content[0].is_error, true);
	TAU_CHECK_INT_EQ(messages[3].content[0].is_error, true);
	TAU_CHECK_INT_EQ(messages[4].content[0].is_error, true);
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "Operation aborted");
	TAU_CHECK_STR_EQ(messages[3].content[0].text, "Operation aborted");
	TAU_CHECK_STR_EQ(messages[4].content[0].text, "Operation aborted");
	tau_agent_free(agent);
}

static void test_provider_error(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent *agent;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_ERROR;
	agent = make_agent(&script, &rec, NULL, 0, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 2);
	messages = tau_agent_messages(agent);
	TAU_CHECK_INT_EQ(messages[1].stop_reason, TAU_AI_STOP_ERROR);
	TAU_CHECK_STR_EQ(messages[1].error_message, "boom");
	TAU_CHECK_STR_EQ(rec.error, "boom");
	TAU_CHECK_INT_EQ(rec.turn_end_count, 1);
	TAU_CHECK_INT_EQ(rec.tool_start_count, 0);
	tau_agent_free(agent);
}

static void test_provider_error_event_without_message(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent *agent;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_ERROR_EVENT_ONLY;
	agent = make_agent(&script, &rec, NULL, 0, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 2);
	messages = tau_agent_messages(agent);
	TAU_CHECK_INT_EQ(messages[1].stop_reason, TAU_AI_STOP_ERROR);
	TAU_CHECK_STR_EQ(messages[1].error_message, "boom");
	TAU_CHECK_STR_EQ(rec.error, "boom");
	TAU_CHECK_INT_EQ(rec.message_start_count, 2);
	TAU_CHECK_INT_EQ(rec.turn_end_count, 1);
	TAU_CHECK_INT_EQ(rec.tool_start_count, 0);
	tau_agent_free(agent);
}

static void test_context_only_continuation(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;
	const tau_ai_message *messages;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TEXT;
	script.first_text = "first";
	script.second_text = "second";
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.finish_turn = continue_once;
	config.finish_turn_ctx = &rec;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 2);
	TAU_CHECK_INT_EQ(rec.finish_calls, 2);
	TAU_CHECK_INT_EQ(rec.turn_end_count, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 3);
	messages = tau_agent_messages(agent);
	TAU_CHECK_STR_EQ(messages[2].content[0].text, "second");
	tau_agent_free(agent);
}

static void test_finish_turn_ordering(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent_tool tools[1];
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TOOL_THEN_TEXT;
	script.second_text = "done";
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.finish_turn = finish_record;
	config.finish_turn_ctx = &rec;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(rec.finish_calls, 2);
	TAU_CHECK_INT_EQ(rec.finish_tool_results, 1);
	TAU_CHECK_INT_EQ(rec.finish_message_end_count, 3);
	TAU_CHECK_INT_EQ(rec.finish_turn_end_count, 0);
	TAU_CHECK_INT_EQ(rec.finish_last_role, TAU_AI_ROLE_TOOL_RESULT);
	TAU_CHECK_INT_EQ(rec.turn_end_count, 2);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	tau_agent_free(agent);
}

static void test_prepare_next_turn_steering(void) {
	script_ctx script;
	agent_ctx rec;
	next_steer_ctx steer;
	tau_agent_tool tools[1];
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	memset(&steer, 0, sizeof(steer));
	script.mode = SCRIPT_TOOL_THEN_TEXT;
	script.second_text = "done";
	init_message(&steer.steering, TAU_AI_ROLE_USER, "late");
	tools[0] = (tau_agent_tool){
		"echo", "Echo text",
		"{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}",
		TAU_AGENT_TOOL_EXEC_INHERIT, echo_execute, &script, NULL, NULL, NULL};
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.tools = tools;
	config.tool_len = 1;
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.prepare_next_turn = prepare_next_steer;
	config.prepare_next_turn_ctx = &steer;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(steer.calls, 1);
	TAU_CHECK_INT_EQ(script.calls, 2);
	TAU_CHECK_INT_EQ(script.request_log_count, 2);
	TAU_CHECK_STR_EQ(script.request_last_text[1], "late");
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 5);
	tau_ai_message_free(&steer.steering);
	tau_agent_free(agent);
}

static void test_finish_turn_end(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent *agent;
	tau_agent_config config;
	tau_err err;
	tau_ai_message follow;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TEXT;
	script.first_text = "only";
	config = (tau_agent_config){0};
	config.model = "script-model";
	config.stream = script_stream;
	config.stream_userdata = &script;
	config.on_event = record;
	config.event_ctx = &rec;
	config.finish_turn = end_turn;
	agent = tau_agent_new(&config, &err);
	TAU_CHECK(agent != NULL);
	init_message(&follow, TAU_AI_ROLE_USER, "never");
	TAU_CHECK_INT_EQ(tau_agent_follow_up(agent, &follow, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "go", &err), TAU_OK);
	TAU_CHECK_INT_EQ(script.calls, 1);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 2);
	TAU_CHECK_INT_EQ(rec.turn_end_count, 1);
	tau_ai_message_free(&follow);
	tau_agent_free(agent);
}

static void test_append_messages(void) {
	script_ctx script;
	agent_ctx rec;
	tau_agent *agent;
	tau_ai_message history[2];
	tau_err err;

	memset(&script, 0, sizeof(script));
	memset(&rec, 0, sizeof(rec));
	script.mode = SCRIPT_TEXT;
	script.first_text = "seeded reply";
	agent = make_agent(&script, &rec, NULL, 0, &err);
	TAU_CHECK(agent != NULL);
	init_message(&history[0], TAU_AI_ROLE_USER, "old question");
	init_message(&history[1], TAU_AI_ROLE_ASSISTANT, "old answer");
	TAU_CHECK_INT_EQ(tau_agent_append_messages(agent, history, 2, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 2);
	TAU_CHECK_INT_EQ(rec.type_count, 0);
	TAU_CHECK_INT_EQ(tau_agent_prompt(agent, "new question", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_message_count(agent), 4);
	TAU_CHECK_INT_EQ(script.request_log_count, 1);
	TAU_CHECK_INT_EQ(script.request_message_count[0], 3);
	TAU_CHECK_STR_EQ(script.request_first_text[0], "old question");
	TAU_CHECK_STR_EQ(script.request_last_text[0], "new question");
	TAU_CHECK_STR_EQ(tau_agent_messages(agent)[0].content[0].text, "old question");
	TAU_CHECK_STR_EQ(tau_agent_messages(agent)[3].content[0].text, "seeded reply");
	tau_ai_message_free(&history[0]);
	tau_ai_message_free(&history[1]);
	tau_agent_free(agent);
}

static void test_tool_result_helpers(void) {
	static const unsigned char image[] = {0x01, 0x02, 0x03};
	tau_agent_tool_result result;
	tau_err err;

	tau_agent_tool_result_init(&result);
	TAU_CHECK_INT_EQ(tau_agent_tool_result_set_text(&result, "a", 1, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_tool_result_append_text(&result, "b", 1, &err), TAU_OK);
	TAU_CHECK_STR_EQ(result.text, "ab");
	TAU_CHECK_INT_EQ(tau_agent_tool_result_set_details(&result, "{\"x\":1}", &err), TAU_OK);
	TAU_CHECK_STR_EQ(result.details_json, "{\"x\":1}");
	TAU_CHECK_INT_EQ(tau_agent_tool_result_set_error(&result, "fail", 4, &err), TAU_OK);
	TAU_CHECK_INT_EQ(result.is_error, true);
	TAU_CHECK_STR_EQ(result.text, "fail");
	TAU_CHECK_INT_EQ(tau_agent_tool_result_add_text(&result, "part", 4, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_agent_tool_result_add_image(&result, "image/png", image,
													 sizeof(image), &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(result.part_len, 2);
	TAU_CHECK_INT_EQ(result.parts[0].type, TAU_AI_CONTENT_TEXT);
	TAU_CHECK_STR_EQ(result.parts[0].text, "part");
	TAU_CHECK_INT_EQ(result.parts[1].type, TAU_AI_CONTENT_IMAGE);
	TAU_CHECK_MEM_EQ(result.parts[1].data, image, sizeof(image));
	tau_agent_tool_result_free(&result);
	TAU_CHECK(result.text == NULL);
	TAU_CHECK(result.parts == NULL);
}

int main(void) {
	test_faux_text();
	test_invalid_tool_config();
	test_tool_then_text();
	test_prepare_tool_arguments();
	test_before_tool_call_mutates_args();
	test_length_truncated_tool();
	test_terminate_all_tool_batch();
	test_mixed_terminate_tool_batch();
	test_structured_tool_result();
	test_steering();
	test_follow_up();
	test_clear_queues();
	test_queue_one_at_a_time();
	test_continue_with_queued_steering();
	test_async_tool_sequential();
	test_async_tools_overlap();
	test_parallel_tool_events();
	test_tool_execution_mode_forces_sequential();
	test_transform_context();
	test_prepare_request();
	test_prepare_next_turn();
	test_prepare_next_turn_rejects_empty_model();
	test_prepare_next_turn_replaces_tools();
	test_prepare_next_turn_replaces_context();
	test_tool_failures_and_hooks();
	test_request_cancellation();
	test_abort_before_tool();
	test_abort_keeps_tool_pairing();
	test_abort_keeps_tool_pairing_parallel();
	test_provider_error();
	test_provider_error_event_without_message();
	test_context_only_continuation();
	test_finish_turn_ordering();
	test_prepare_next_turn_steering();
	test_finish_turn_end();
	test_append_messages();
	test_tool_result_helpers();
	TAU_TEST_REPORT("test_agent");
}
