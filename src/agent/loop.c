#include "agent/loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "agent/internal.h"
#include "agent/tool_job.h"
#include "platform/time.h"
#include "yyjson.h"

typedef struct {
	tau_agent *agent;
	tau_ai_message final;
	tau_err copy_error;
	bool started;
	bool ended;
} stream_capture;

static char *copy_cstr(const char *text, tau_err *err) {
	size_t len;
	char *copy;

	if (text == NULL) {
		return NULL;
	}
	len = strlen(text);
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "agent", "out of memory updating config");
		return NULL;
	}
	memcpy(copy, text, len + 1);
	return copy;
}

static int set_agent_model(tau_agent *agent, const char *model, tau_err *err) {
	char *copy;

	if (model == NULL || model[0] == '\0') {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "model must not be empty");
		return TAU_ERR_INVALID;
	}
	if (agent->model != NULL && strcmp(agent->model, model) == 0) {
		return TAU_OK;
	}
	copy = copy_cstr(model, err);
	if (copy == NULL) {
		return TAU_ERR_NOMEM;
	}
	free(agent->model);
	agent->model = copy;
	agent->config.model = copy;
	return TAU_OK;
}

static int set_agent_thinking(tau_agent *agent, const char *level, tau_err *err) {
	char *copy;

	if (level == NULL) {
		return TAU_OK;
	}
	if (agent->thinking_level != NULL && strcmp(agent->thinking_level, level) == 0) {
		return TAU_OK;
	}
	copy = copy_cstr(level, err);
	if (copy == NULL) {
		return TAU_ERR_NOMEM;
	}
	free(agent->thinking_level);
	agent->thinking_level = copy;
	agent->config.thinking_level = copy;
	return TAU_OK;
}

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

static void emit_agent_start(tau_agent *agent) {
	tau_agent_event event;

	memset(&event, 0, sizeof(event));
	event.type = TAU_AGENT_EVENT_START;
	tau_agent__emit(agent, &event);
}

static void emit_agent_end(tau_agent *agent, size_t first_new) {
	tau_agent_event event;
	size_t count = agent->messages.len - first_new;

	memset(&event, 0, sizeof(event));
	event.type = TAU_AGENT_EVENT_END;
	event.messages = count != 0 ? (const tau_ai_message *)tau_vec_at(&agent->messages, first_new)
								: NULL;
	event.message_len = count;
	tau_agent__emit(agent, &event);
}

static void emit_turn_start(tau_agent *agent) {
	tau_agent_event event;

	memset(&event, 0, sizeof(event));
	event.type = TAU_AGENT_EVENT_TURN_START;
	tau_agent__emit(agent, &event);
}

static void emit_turn_end(tau_agent *agent, const tau_ai_message *assistant,
						  const tau_ai_message *tool_results, size_t tool_result_len) {
	tau_agent_event event;

	memset(&event, 0, sizeof(event));
	event.type = TAU_AGENT_EVENT_TURN_END;
	event.message = assistant;
	event.tool_results = tool_results;
	event.tool_result_len = tool_result_len;
	tau_agent__emit(agent, &event);
}

static void emit_message(tau_agent *agent, tau_agent_event_type type,
						 const tau_ai_message *message) {
	tau_agent_event event;

	memset(&event, 0, sizeof(event));
	event.type = type;
	event.message = message;
	tau_agent__emit(agent, &event);
}

static int make_error_message(tau_agent *agent, const char *text, tau_ai_stop_reason reason,
							  tau_ai_message *out, tau_err *err) {
	const char *provider = agent->config.provider != NULL ? agent->config.provider->api : "agent";
	int rc;

	tau_ai_message_init(out, TAU_AI_ROLE_ASSISTANT, (int64_t)tau_wall_ms());
	rc = tau_ai_message_set_meta(out, provider, agent->config.model, err);
	if (rc != TAU_OK) {
		tau_ai_message_free(out);
		return rc;
	}
	rc = tau_ai_message_set_error(out, text != NULL ? text : "agent error", err);
	if (rc != TAU_OK) {
		tau_ai_message_free(out);
		return rc;
	}
	out->stop_reason = reason;
	return TAU_OK;
}

static void mark_aborted(tau_agent *agent, tau_ai_message *message) {
	if (!agent->aborted) {
		return;
	}
	(void)tau_ai_message_set_error(message, "Operation aborted", NULL);
	message->stop_reason = TAU_AI_STOP_ABORTED;
}

static size_t count_tool_calls(const tau_ai_message *message) {
	size_t i;
	size_t count = 0;

	if (message == NULL) {
		return 0;
	}
	for (i = 0; i < message->content_len; i++) {
		if (message->content[i].type == TAU_AI_CONTENT_TOOL_CALL) {
			count++;
		}
	}
	return count;
}

static bool is_update_event(tau_ai_event_type type) {
	switch (type) {
	case TAU_AI_EVENT_TEXT_START:
	case TAU_AI_EVENT_TEXT_DELTA:
	case TAU_AI_EVENT_TEXT_END:
	case TAU_AI_EVENT_THINKING_START:
	case TAU_AI_EVENT_THINKING_DELTA:
	case TAU_AI_EVENT_THINKING_END:
	case TAU_AI_EVENT_TOOLCALL_START:
	case TAU_AI_EVENT_TOOLCALL_DELTA:
	case TAU_AI_EVENT_TOOLCALL_END:
		return true;
	case TAU_AI_EVENT_START:
	case TAU_AI_EVENT_DONE:
	case TAU_AI_EVENT_ERROR:
		return false;
	}
	return false;
}

static void on_ai_event(const tau_ai_event *event, void *ctx) {
	stream_capture *capture = (stream_capture *)ctx;
	tau_agent_event out;

	if (capture == NULL || event == NULL || capture->ended) {
		return;
	}
	if (event->type == TAU_AI_EVENT_START) {
		if (event->partial != NULL) {
			capture->started = true;
			emit_message(capture->agent, TAU_AGENT_EVENT_MESSAGE_START, event->partial);
		}
		return;
	}
	if (is_update_event(event->type)) {
		if (event->partial == NULL) {
			return;
		}
		if (!capture->started) {
			capture->started = true;
			emit_message(capture->agent, TAU_AGENT_EVENT_MESSAGE_START, event->partial);
		}
		memset(&out, 0, sizeof(out));
		out.type = TAU_AGENT_EVENT_MESSAGE_UPDATE;
		out.message = event->partial;
		out.ai_event = event;
		tau_agent__emit(capture->agent, &out);
		return;
	}
	if (event->type == TAU_AI_EVENT_DONE || event->type == TAU_AI_EVENT_ERROR) {
		const tau_ai_message *source =
			event->message != NULL ? event->message : event->partial;
		const char *event_error =
			event->error != NULL && event->error->message[0] != '\0' ? event->error->message
																	 : NULL;

		if (source != NULL) {
			int rc = tau_ai_message_copy(&capture->final, source, &capture->copy_error);
			if (rc != TAU_OK) {
				return;
			}
			if (capture->final.stop_reason == TAU_AI_STOP_PENDING) {
				capture->final.stop_reason = event->type == TAU_AI_EVENT_DONE
												 ? TAU_AI_STOP_STOP
												 : TAU_AI_STOP_ERROR;
			}
			if (event->type == TAU_AI_EVENT_ERROR && event_error != NULL &&
				(capture->final.error_message == NULL || capture->final.error_message[0] == '\0')) {
				(void)tau_ai_message_set_error(&capture->final, event_error, NULL);
			}
		} else {
			tau_err copy_err;
			const char *message = event_error != NULL
									  ? event_error
									  : "provider stream ended without a message";
			if (make_error_message(capture->agent, message, TAU_AI_STOP_ERROR,
								   &capture->final, &copy_err) != TAU_OK) {
				capture->copy_error = copy_err;
				return;
			}
		}
		mark_aborted(capture->agent, &capture->final);
		if (!capture->started) {
			capture->started = true;
			emit_message(capture->agent, TAU_AGENT_EVENT_MESSAGE_START, &capture->final);
		}
		emit_message(capture->agent, TAU_AGENT_EVENT_MESSAGE_END, &capture->final);
		capture->ended = true;
	}
}

static bool agent_should_abort(void *ctx) {
	tau_agent *agent = (tau_agent *)ctx;

	return agent != NULL && agent->aborted;
}

static int build_request(tau_agent *agent, tau_ai_request *request, tau_err *err) {
	const tau_vec *context = agent->context_active ? &agent->context : &agent->messages;

	if (context->len == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "request has no messages");
		return TAU_ERR_INVALID;
	}
	memset(request, 0, sizeof(*request));
	request->provider = agent->config.provider != NULL ? agent->config.provider->api : "agent";
	request->model = agent->config.model;
	request->messages = (const tau_ai_message *)context->data;
	request->message_len = context->len;
	request->tools = agent->declarations;
	request->tool_len = agent->declaration_len;
	request->system_prompt = agent->config.system_prompt;
	request->api_key = agent->config.api_key;
	request->max_tokens = agent->config.max_tokens;
	request->temperature = agent->config.temperature;
	request->has_temperature = agent->config.has_temperature;
	request->thinking_level = agent->config.thinking_level;
	request->timeout_ms = agent->config.timeout_ms;
	request->max_retries = agent->config.max_retries;
	request->max_retry_delay_ms = agent->config.max_retry_delay_ms;
	request->should_abort = agent_should_abort;
	request->abort_ctx = agent;
	return TAU_OK;
}

static int stream_assistant(tau_agent *agent, const tau_ai_message **assistant, tau_err *err) {
	stream_capture capture;
	tau_ai_request request;
	tau_ai_message *stored;
	int rc;

	memset(&capture, 0, sizeof(capture));
	capture.agent = agent;
	rc = build_request(agent, &request, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (agent->config.transform_context != NULL) {
		rc = agent->config.transform_context(agent, &request,
											 agent->config.transform_context_ctx, err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	if (agent->config.prepare_request != NULL) {
		rc = agent->config.prepare_request(agent, &request, agent->config.prepare_request_ctx,
										  err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	if (agent->config.stream != NULL) {
		rc = agent->config.stream(agent->config.stream_userdata, &request, on_ai_event, &capture,
								  err);
	} else {
		rc = tau_ai_provider_stream(agent->config.provider, &request, agent->config.base_url,
									on_ai_event, &capture, err);
	}
	if (capture.copy_error.code != TAU_OK) {
		tau_ai_message_free(&capture.final);
		tau_agent__set_error(agent, &capture.copy_error);
		return capture.copy_error.code;
	}
	if (!capture.ended) {
		const char *message = rc != TAU_OK && err != NULL && err->message[0] != '\0'
								  ? err->message
								  : "provider stream ended without a result";
		tau_err make_err;
		tau_ai_message_free(&capture.final);
		if (make_error_message(agent, message, TAU_AI_STOP_ERROR, &capture.final, &make_err) !=
			TAU_OK) {
			tau_agent__set_error(agent, &make_err);
			return make_err.code;
		}
		if (!capture.started) {
			capture.started = true;
			emit_message(agent, TAU_AGENT_EVENT_MESSAGE_START, &capture.final);
		}
		emit_message(agent, TAU_AGENT_EVENT_MESSAGE_END, &capture.final);
	}
	mark_aborted(agent, &capture.final);
	stored = tau_agent__push_message(agent, &capture.final, err);
	if (stored == NULL) {
		tau_ai_message_free(&capture.final);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	{
		size_t assistant_index = agent->messages.len - 1;
		size_t tool_calls = count_tool_calls(stored);

		if (tool_calls != 0) {
			if (agent->messages.len > SIZE_MAX - tool_calls) {
				tau_err_set(err, TAU_ERR_NOMEM, "agent", "too many tool results");
				return TAU_ERR_NOMEM;
			}
			if (tau_vec_reserve(&agent->messages, agent->messages.len + tool_calls, err) !=
				TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			stored = (tau_ai_message *)tau_vec_at(&agent->messages, assistant_index);
		}
	}
	*assistant = stored;
	return TAU_OK;
}

static bool value_matches_type(yyjson_val *value, const char *type) {
	if (value == NULL || type == NULL) {
		return true;
	}
	if (strcmp(type, "string") == 0) {
		return yyjson_is_str(value);
	}
	if (strcmp(type, "number") == 0) {
		return yyjson_is_num(value);
	}
	if (strcmp(type, "integer") == 0) {
		return yyjson_is_int(value);
	}
	if (strcmp(type, "boolean") == 0) {
		return yyjson_is_bool(value);
	}
	if (strcmp(type, "object") == 0) {
		return yyjson_is_obj(value);
	}
	if (strcmp(type, "array") == 0) {
		return yyjson_is_arr(value);
	}
	if (strcmp(type, "null") == 0) {
		return yyjson_is_null(value);
	}
	return true;
}

static int validate_tool_arguments(const tau_agent_tool *tool, const char *arguments_json,
								   tau_err *err) {
	const char *args = arguments_json != NULL && arguments_json[0] != '\0' ? arguments_json : "{}";
	const char *tool_name = tool->name != NULL ? tool->name : "";
	yyjson_doc *args_doc;
	yyjson_doc *schema_doc = NULL;
	yyjson_val *args_root;
	yyjson_val *schema_root = NULL;
	yyjson_val *required;
	int rc = TAU_OK;

	args_doc = read_json(args, strlen(args));
	if (args_doc == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "agent", "invalid arguments for tool %s", tool_name);
		return TAU_ERR_JSON;
	}
	args_root = yyjson_doc_get_root(args_doc);
	if (args_root == NULL || !yyjson_is_obj(args_root)) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "arguments for tool %s must be an object",
					tool_name);
		yyjson_doc_free(args_doc);
		return TAU_ERR_INVALID;
	}
	if (tool->parameters_json != NULL && tool->parameters_json[0] != '\0') {
		schema_doc = read_json(tool->parameters_json, strlen(tool->parameters_json));
		if (schema_doc == NULL) {
			tau_err_set(err, TAU_ERR_JSON, "agent", "invalid schema for tool %s", tool_name);
			yyjson_doc_free(args_doc);
			return TAU_ERR_JSON;
		}
		schema_root = yyjson_doc_get_root(schema_doc);
	}
	if (schema_root != NULL && yyjson_is_obj(schema_root)) {
		required = obj_get(schema_root, "required");
		if (required != NULL && yyjson_is_arr(required)) {
			size_t index;
			size_t count;
			yyjson_val *item;

			yyjson_arr_foreach(required, index, count, item) {
				const char *name;
				yyjson_val *value;
				yyjson_val *properties;
				yyjson_val *property;

				(void)index;
				(void)count;
				if (!yyjson_is_str(item)) {
					continue;
				}
				name = yyjson_get_str(item);
				value = obj_get(args_root, name);
				if (value == NULL) {
					tau_err_set(err, TAU_ERR_INVALID, "agent",
								"missing required argument \"%s\" for tool %s", name, tool_name);
					rc = TAU_ERR_INVALID;
					goto done;
				}
				properties = obj_get(schema_root, "properties");
				property = obj_get(properties, name);
				if (property != NULL && yyjson_is_obj(property)) {
					const char *type = val_str(property, "type");
					if (type != NULL && !value_matches_type(value, type)) {
						tau_err_set(err, TAU_ERR_INVALID, "agent",
									"argument \"%s\" for tool %s must be %s", name, tool_name,
									type);
						rc = TAU_ERR_INVALID;
						goto done;
					}
				}
			}
		}
	}
done:
	if (schema_doc != NULL) {
		yyjson_doc_free(schema_doc);
	}
	yyjson_doc_free(args_doc);
	return rc;
}

static void set_result_error(tau_agent_tool_result *result, const char *text) {
	tau_err ignored;

	tau_err_clear(&ignored);
	(void)tau_agent_tool_result_set_error(result, text != NULL ? text : "tool error",
										  text != NULL ? strlen(text) : 0, &ignored);
}

static const tau_agent_tool *find_tool(tau_agent *agent, const char *name) {
	size_t i;

	for (i = 0; i < agent->tool_len; i++) {
		if (agent->tools[i].name != NULL && strcmp(agent->tools[i].name, name) == 0) {
			return &agent->tools[i];
		}
	}
	return NULL;
}

static int make_tool_result_message(tau_agent *agent, const tau_agent_tool_call *call,
									const tau_agent_tool_result *result, tau_ai_message *out,
									tau_err *err) {
	tau_ai_content *content;
	const char *text = result->part_len == 0 && result->text != NULL ? result->text : "";
	size_t text_len = result->part_len == 0 ? result->text_len : 0;
	size_t i;
	int rc;

	tau_ai_message_init(out, TAU_AI_ROLE_TOOL_RESULT, (int64_t)tau_wall_ms());
	content = tau_ai_message_add(out, TAU_AI_CONTENT_TOOL_RESULT, err);
	if (content == NULL) {
		tau_ai_message_free(out);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	rc = tau_ai_content_set_tool_result(content, call->id != NULL ? call->id : "",
										call->name != NULL ? call->name : "", text,
										text_len, result->is_error, err);
	for (i = 0; rc == TAU_OK && i < result->part_len; i++) {
		const tau_ai_content *part = &result->parts[i];
		tau_ai_content *copy = tau_ai_content_add_part(content, part->type, err);

		if (copy == NULL) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		} else if (part->type == TAU_AI_CONTENT_TEXT) {
			rc = tau_ai_content_set_text(copy, part->text != NULL ? part->text : "",
										 part->text_len, err);
		} else if (part->type == TAU_AI_CONTENT_IMAGE) {
			rc = tau_ai_content_set_image(copy, part->mime_type, part->data, part->data_len, err);
		}
	}
	if (rc != TAU_OK) {
		tau_ai_message_free(out);
		return rc;
	}
	out->usage = result->usage;
	(void)agent;
	return TAU_OK;
}

static int append_tool_result(tau_agent *agent, const tau_agent_tool_call *call,
							  const tau_agent_tool_result *result, tau_err *err) {
	tau_ai_message message;
	tau_ai_message *stored;
	int rc;

	rc = make_tool_result_message(agent, call, result, &message, err);
	if (rc != TAU_OK) {
		return rc;
	}
	stored = tau_agent__push_message(agent, &message, err);
	if (stored == NULL) {
		tau_ai_message_free(&message);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	emit_message(agent, TAU_AGENT_EVENT_MESSAGE_START, stored);
	emit_message(agent, TAU_AGENT_EVENT_MESSAGE_END, stored);
	return TAU_OK;
}

static int prepare_tool_arguments(const tau_agent_tool *tool, tau_agent_tool_call *call,
								  tau_str *prepared, tau_err *err) {
	int rc;

	if (tool->prepare_arguments == NULL) {
		return TAU_OK;
	}
	rc = tool->prepare_arguments(call->arguments_json, prepared, tool->userdata, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (prepared->len != 0) {
		call->arguments_json = tau_str_cstr(prepared);
	}
	return TAU_OK;
}

static int start_tool_async(tau_agent *agent, const tau_agent_tool *tool,
							const tau_agent_tool_call *call, tau_agent_tool_result *result,
							tau_agent_tool_job **job_out, tau_err *err) {
	tau_agent_tool_job *job;
	int rc;

	*job_out = NULL;
	job = tau_agent__tool_job_new(result, tool->cancel, tool->userdata, err);
	if (job == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	rc = tool->start(agent, call, result, job, tool->userdata, err);
	if (rc != TAU_OK) {
		tau_agent__tool_job_free(job);
		return rc;
	}
	*job_out = job;
	return TAU_OK;
}

static int wait_tool_async(tau_agent *agent, tau_agent_tool_job *job, tau_err *err) {
	int rc = tau_agent__tool_job_wait(job, &agent->aborted, err);

	tau_agent__tool_job_free(job);
	return rc;
}

static int execute_tool_batch_sequential(tau_agent *agent, const tau_ai_message *assistant,
										 size_t *result_start, size_t *result_count,
										 bool *terminate, tau_err *err) {
	bool all_terminate = true;
	size_t completed = 0;
	size_t i;

	*result_start = agent->messages.len;
	*result_count = 0;
	*terminate = false;
	for (i = 0; i < assistant->content_len; i++) {
		const tau_ai_content *content = &assistant->content[i];
		tau_agent_tool_call call;
		tau_agent_tool_result result;
		tau_str prepared;
		const tau_agent_tool *tool;
		tau_agent_event event;
		tau_agent_before_tool_decision decision;
		tau_err tool_err;
		int rc;

		if (content->type != TAU_AI_CONTENT_TOOL_CALL) {
			continue;
		}
		call.id = content->tool_call_id;
		call.name = content->tool_name;
		call.arguments_json = content->arguments_json != NULL ? content->arguments_json : "{}";
		call.content_index = i;
		tau_agent_tool_result_init(&result);
		tau_str_init(&prepared);
		memset(&event, 0, sizeof(event));
		event.type = TAU_AGENT_EVENT_TOOL_EXECUTION_START;
		event.tool_call = &call;
		tau_agent__emit(agent, &event);

		if (agent->aborted) {
			set_result_error(&result, "Operation aborted");
		} else if (assistant->stop_reason == TAU_AI_STOP_LENGTH) {
			char message[512];
			(void)snprintf(message, sizeof(message),
						   "Tool call \"%s\" was not executed: the response hit the output token "
						   "limit, so its arguments may be truncated. Re-issue the tool call with "
						   "complete arguments.",
						   call.name != NULL ? call.name : "");
			set_result_error(&result, message);
		} else {
			tool = find_tool(agent, call.name != NULL ? call.name : "");
			if (tool == NULL) {
				char message[512];
				(void)snprintf(message, sizeof(message), "Tool %s not found",
							   call.name != NULL ? call.name : "");
				set_result_error(&result, message);
			} else {
				tau_err_clear(&tool_err);
				rc = prepare_tool_arguments(tool, &call, &prepared, &tool_err);
				if (rc != TAU_OK) {
					set_result_error(&result, tool_err.message[0] != '\0'
												 ? tool_err.message
												 : "tool argument preparation failed");
				} else if (validate_tool_arguments(tool, call.arguments_json,
												   &tool_err) != TAU_OK) {
					set_result_error(&result, tool_err.message);
				} else {
					memset(&decision, 0, sizeof(decision));
					if (agent->config.before_tool_call != NULL) {
						agent->config.before_tool_call(agent, &call, call.arguments_json,
													   &decision,
													   agent->config.before_tool_ctx);
					}
					if (agent->aborted) {
						set_result_error(&result, "Operation aborted");
					} else if (decision.block) {
						set_result_error(&result, decision.reason != NULL
													 ? decision.reason
													 : "Tool execution was blocked");
						result.terminate = decision.terminate;
					} else {
						uint64_t start_ms = tau_now_ms();
						tau_err_clear(&tool_err);
						if (tool->start != NULL) {
							tau_agent_tool_job *job = NULL;

							rc = start_tool_async(agent, tool, &call, &result, &job,
												  &tool_err);
							if (rc == TAU_OK) {
								rc = wait_tool_async(agent, job, &tool_err);
							}
						} else {
							rc = tool->execute(agent, &call, &result, tool->userdata,
											   &tool_err);
						}
						result.duration_ms = tau_now_ms() - start_ms;
						if (rc != TAU_OK) {
							if (result.text == NULL || result.text_len == 0) {
								set_result_error(&result, tool_err.message[0] != '\0'
															 ? tool_err.message
															 : "tool execution failed");
							} else {
								result.is_error = true;
							}
						}
						if (agent->config.after_tool_call != NULL) {
							agent->config.after_tool_call(agent, &call, &result,
														  agent->config.after_tool_ctx);
						}
					}
				}
			}
		}

		memset(&event, 0, sizeof(event));
		event.type = TAU_AGENT_EVENT_TOOL_EXECUTION_END;
		event.tool_call = &call;
		event.tool_result = &result;
		event.is_error = result.is_error;
		event.duration_ms = result.duration_ms;
		tau_agent__emit(agent, &event);

		rc = append_tool_result(agent, &call, &result, err);
		if (rc != TAU_OK) {
			tau_agent_tool_result_free(&result);
			tau_str_free(&prepared);
			return rc;
		}
		if (!result.terminate) {
			all_terminate = false;
		}
		completed++;
		tau_agent_tool_result_free(&result);
		tau_str_free(&prepared);
	}
	/*
	 * On abort the remaining tool calls still get an "Operation aborted"
	 * result: both OpenAI and Anthropic reject a tool_use block without its
	 * matching tool_result on the following turn.
	 */
	*result_count = agent->messages.len - *result_start;
	*terminate = completed != 0 && all_terminate;
	return TAU_OK;
}

typedef struct {
	tau_agent_tool_call call;
	const tau_agent_tool *tool;
	tau_agent_tool_result result;
	tau_str prepared_args;
	tau_agent_tool_job *job;
	uint64_t start_ms;
	bool pending;
} tool_batch_item;

static void emit_tool_start(tau_agent *agent, const tau_agent_tool_call *call) {
	tau_agent_event event;

	memset(&event, 0, sizeof(event));
	event.type = TAU_AGENT_EVENT_TOOL_EXECUTION_START;
	event.tool_call = call;
	tau_agent__emit(agent, &event);
}

static void emit_tool_end(tau_agent *agent, const tau_agent_tool_call *call,
						  const tau_agent_tool_result *result) {
	tau_agent_event event;

	memset(&event, 0, sizeof(event));
	event.type = TAU_AGENT_EVENT_TOOL_EXECUTION_END;
	event.tool_call = call;
	event.tool_result = result;
	event.is_error = result->is_error;
	event.duration_ms = result->duration_ms;
	tau_agent__emit(agent, &event);
}

/*
 * Parallel mode follows pi's scheduling order: all tool calls are prepared and
 * started first, immediate results end during preparation, and prepared calls
 * are executed before their result messages are appended in original order.
 * Tool callbacks are synchronous in C, so execution itself is serialized.
 */
static int execute_tool_batch_parallel(tau_agent *agent, const tau_ai_message *assistant,
									   size_t *result_start, size_t *result_count,
									   bool *terminate, tau_err *err) {
	size_t total = count_tool_calls(assistant);
	tool_batch_item *items;
	size_t item_count = 0;
	size_t i;
	bool all_terminate;
	int rc = TAU_OK;

	*result_start = agent->messages.len;
	*result_count = 0;
	*terminate = false;
	if (total == 0) {
		return TAU_OK;
	}
	items = (tool_batch_item *)calloc(total, sizeof(*items));
	if (items == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "agent", "out of memory preparing tools");
		return TAU_ERR_NOMEM;
	}

	for (i = 0; i < assistant->content_len; i++) {
		const tau_ai_content *content = &assistant->content[i];
		tool_batch_item *item;
		tau_agent_before_tool_decision decision;
		tau_err tool_err;

		if (content->type != TAU_AI_CONTENT_TOOL_CALL) {
			continue;
		}
		item = &items[item_count];
		item->call.id = content->tool_call_id;
		item->call.name = content->tool_name;
		item->call.arguments_json =
			content->arguments_json != NULL ? content->arguments_json : "{}";
		item->call.content_index = i;
		tau_agent_tool_result_init(&item->result);
		tau_str_init(&item->prepared_args);
		emit_tool_start(agent, &item->call);

		if (agent->aborted) {
			set_result_error(&item->result, "Operation aborted");
			emit_tool_end(agent, &item->call, &item->result);
			item_count++;
			continue;
		}
		if (assistant->stop_reason == TAU_AI_STOP_LENGTH) {
			char message[512];
			(void)snprintf(message, sizeof(message),
						   "Tool call \"%s\" was not executed: the response hit the output token "
						   "limit, so its arguments may be truncated. Re-issue the tool call with "
						   "complete arguments.",
						   item->call.name != NULL ? item->call.name : "");
			set_result_error(&item->result, message);
			emit_tool_end(agent, &item->call, &item->result);
			item_count++;
			continue;
		}
		item->tool = find_tool(agent, item->call.name != NULL ? item->call.name : "");
		if (item->tool == NULL) {
			char message[512];
			(void)snprintf(message, sizeof(message), "Tool %s not found",
						   item->call.name != NULL ? item->call.name : "");
			set_result_error(&item->result, message);
			emit_tool_end(agent, &item->call, &item->result);
			item_count++;
			continue;
		}
		tau_err_clear(&tool_err);
		rc = prepare_tool_arguments(item->tool, &item->call, &item->prepared_args,
									&tool_err);
		if (rc != TAU_OK) {
			set_result_error(&item->result, tool_err.message[0] != '\0'
											 ? tool_err.message
											 : "tool argument preparation failed");
			emit_tool_end(agent, &item->call, &item->result);
			item_count++;
			rc = TAU_OK;
			continue;
		}
		rc = validate_tool_arguments(item->tool, item->call.arguments_json, &tool_err);
		if (rc != TAU_OK) {
			set_result_error(&item->result, tool_err.message);
			emit_tool_end(agent, &item->call, &item->result);
			item_count++;
			rc = TAU_OK;
			continue;
		}
		memset(&decision, 0, sizeof(decision));
		if (agent->config.before_tool_call != NULL) {
			agent->config.before_tool_call(agent, &item->call, item->call.arguments_json,
										   &decision, agent->config.before_tool_ctx);
		}
		if (agent->aborted) {
			set_result_error(&item->result, "Operation aborted");
			emit_tool_end(agent, &item->call, &item->result);
			item_count++;
			continue;
		}
		if (decision.block) {
			set_result_error(&item->result, decision.reason != NULL ? decision.reason
																	: "Tool execution was blocked");
			item->result.terminate = decision.terminate;
			emit_tool_end(agent, &item->call, &item->result);
			item_count++;
			continue;
		}
		item->pending = true;
		item->start_ms = tau_now_ms();
		if (item->tool->start != NULL) {
			rc = start_tool_async(agent, item->tool, &item->call, &item->result,
								  &item->job, &tool_err);
			if (rc != TAU_OK) {
				set_result_error(&item->result, tool_err.message[0] != '\0'
												 ? tool_err.message
												 : "tool execution failed");
				emit_tool_end(agent, &item->call, &item->result);
				item->pending = false;
			}
			rc = TAU_OK;
		}
		item_count++;
	}

	/*
	 * Async jobs are already running. Execute synchronous tools while they
	 * make progress, then wait for the async jobs in call order.
	 */
	for (i = 0; i < item_count; i++) {
		tool_batch_item *item = &items[i];

		if (!item->pending || item->job != NULL) {
			continue;
		}
		if (agent->aborted) {
			set_result_error(&item->result, "Operation aborted");
		} else {
			tau_err tool_err;
			uint64_t start_ms = item->start_ms;
			int tool_rc;

			tau_err_clear(&tool_err);
			tool_rc = item->tool->execute(agent, &item->call, &item->result,
										  item->tool->userdata, &tool_err);
			item->result.duration_ms = tau_now_ms() - start_ms;
			if (tool_rc != TAU_OK) {
				if (item->result.text == NULL || item->result.text_len == 0) {
					set_result_error(&item->result, tool_err.message[0] != '\0'
														? tool_err.message
														: "tool execution failed");
				} else {
					item->result.is_error = true;
				}
			}
			if (agent->config.after_tool_call != NULL) {
				agent->config.after_tool_call(agent, &item->call, &item->result,
											  agent->config.after_tool_ctx);
			}
		}
		emit_tool_end(agent, &item->call, &item->result);
	}

	for (i = 0; i < item_count; i++) {
		tool_batch_item *item = &items[i];

		if (!item->pending || item->job == NULL) {
			continue;
		}
		{
			tau_err tool_err;
			int tool_rc;

			tau_err_clear(&tool_err);
			tool_rc = wait_tool_async(agent, item->job, &tool_err);
			item->job = NULL;
			item->result.duration_ms = tau_now_ms() - item->start_ms;
			if (tool_rc != TAU_OK) {
				if (item->result.text == NULL || item->result.text_len == 0) {
					set_result_error(&item->result, tool_err.message[0] != '\0'
														? tool_err.message
														: "tool execution failed");
				} else {
					item->result.is_error = true;
				}
			}
			if (agent->config.after_tool_call != NULL) {
				agent->config.after_tool_call(agent, &item->call, &item->result,
											  agent->config.after_tool_ctx);
			}
		}
		emit_tool_end(agent, &item->call, &item->result);
	}

	for (i = 0; i < item_count; i++) {
		rc = append_tool_result(agent, &items[i].call, &items[i].result, err);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	*result_count = item_count;
	all_terminate = item_count != 0;
	for (i = 0; i < item_count; i++) {
		if (!items[i].result.terminate) {
			all_terminate = false;
			break;
		}
	}
	*terminate = all_terminate;

done:
	for (i = 0; i < item_count; i++) {
		tau_agent_tool_result_free(&items[i].result);
		tau_str_free(&items[i].prepared_args);
	}
	free(items);
	return rc;
}

static bool batch_requires_sequential(tau_agent *agent, const tau_ai_message *assistant) {
	size_t i;

	for (i = 0; i < assistant->content_len; i++) {
		const tau_ai_content *content = &assistant->content[i];
		const tau_agent_tool *tool;

		if (content->type != TAU_AI_CONTENT_TOOL_CALL) {
			continue;
		}
		tool = find_tool(agent, content->tool_name != NULL ? content->tool_name : "");
		if (tool != NULL && tool->execution_mode == TAU_AGENT_TOOL_EXEC_SEQUENTIAL) {
			return true;
		}
	}
	return false;
}

static int execute_tool_batch(tau_agent *agent, const tau_ai_message *assistant,
							  size_t *result_start, size_t *result_count, bool *terminate,
							  tau_err *err) {
	if (agent->config.tool_mode == TAU_AGENT_TOOL_PARALLEL &&
		!batch_requires_sequential(agent, assistant)) {
		return execute_tool_batch_parallel(agent, assistant, result_start, result_count,
										   terminate, err);
	}
	return execute_tool_batch_sequential(agent, assistant, result_start, result_count,
										 terminate, err);
}

static int inject_pending(tau_agent *agent, tau_vec *pending, tau_err *err) {
	size_t i;

	for (i = 0; i < pending->len; i++) {
		tau_ai_message *message = (tau_ai_message *)tau_vec_at(pending, i);
		tau_ai_message *stored = tau_agent__push_message(agent, message, err);
		if (stored == NULL) {
			tau_agent__free_messages(pending);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		emit_message(agent, TAU_AGENT_EVENT_MESSAGE_START, stored);
		emit_message(agent, TAU_AGENT_EVENT_MESSAGE_END, stored);
	}
	tau_agent__free_messages(pending);
	return TAU_OK;
}

static int prepare_prompts(const tau_ai_message *prompts, size_t prompt_len, tau_vec *out,
						   tau_err *err);

static int run_loop(tau_agent *agent, size_t first_new, bool skip_initial_steering,
					tau_err *err) {
	tau_vec pending;
	bool last_completed = false;
	bool explicit_continue = false;
	bool has_more = true;
	size_t last_assistant_index = 0;
	size_t last_tool_start = 0;
	size_t last_tool_count = 0;
	int rc;

	if (skip_initial_steering) {
		rc = tau_vec_init(&pending, sizeof(tau_ai_message), err);
	} else {
		rc = tau_agent__take_queue(agent, &agent->steering, agent->config.steering_mode,
								   &pending, err);
	}
	if (rc != TAU_OK) {
		return rc;
	}
	while (1) {
		has_more = true;
		while (has_more || pending.len != 0) {
			const tau_ai_message *assistant = NULL;
			const tau_ai_message *tool_results = NULL;
			tau_vec prepared;
			size_t assistant_index;
			size_t tool_result_start = 0;
			size_t tool_result_count = 0;
			bool terminate = false;
			tau_agent_turn_action decision = TAU_AGENT_TURN_DEFAULT;

			memset(&prepared, 0, sizeof(prepared));
			if (last_completed) {
				if (agent->config.prepare_next_turn != NULL) {
					tau_agent_next_turn_update update;
					const tau_ai_message *last_assistant =
						(const tau_ai_message *)tau_vec_at(&agent->messages,
														  last_assistant_index);
					const tau_ai_message *last_tools =
						last_tool_count != 0
							? (const tau_ai_message *)tau_vec_at(&agent->messages,
																 last_tool_start)
							: NULL;

					memset(&update, 0, sizeof(update));
					rc = agent->config.prepare_next_turn(
						agent, last_assistant, last_tools, last_tool_count, &update,
						agent->config.prepare_next_turn_ctx, err);
					if (rc != TAU_OK) {
						tau_agent__free_messages(&pending);
						return rc;
					}
					if (update.replace_context) {
						rc = tau_agent__replace_context(agent, update.context_messages,
														update.context_message_len, err);
						if (rc != TAU_OK) {
							tau_agent__free_messages(&pending);
							return rc;
						}
					}
					if (update.model != NULL) {
						rc = set_agent_model(agent, update.model, err);
						if (rc != TAU_OK) {
							tau_agent__free_messages(&pending);
							return rc;
						}
					}
					if (update.thinking_level != NULL) {
						rc = set_agent_thinking(agent, update.thinking_level, err);
						if (rc != TAU_OK) {
							tau_agent__free_messages(&pending);
							return rc;
						}
					}
					if (update.replace_tools) {
						rc = tau_agent__set_tools(agent, update.tools, update.tool_len, err);
						if (rc != TAU_OK) {
							tau_agent__free_messages(&pending);
							return rc;
						}
					}
					if (update.message_len != 0) {
						if (update.messages == NULL) {
							tau_err_set(err, TAU_ERR_INVALID, "agent",
										"prepare_next_turn returned null messages");
							tau_agent__free_messages(&pending);
							return TAU_ERR_INVALID;
						}
						rc = prepare_prompts(update.messages, update.message_len, &prepared,
											 err);
						if (rc != TAU_OK) {
							tau_agent__free_messages(&pending);
							return rc;
						}
					}
				}
				if (pending.len == 0) {
					rc = tau_agent__take_queue(agent, &agent->steering,
											   agent->config.steering_mode, &pending, err);
					if (rc != TAU_OK) {
						tau_agent__free_messages(&prepared);
						return rc;
					}
				}
				emit_turn_start(agent);
			}
			if (prepared.len != 0) {
				size_t i;

				for (i = 0; i < prepared.len; i++) {
					tau_ai_message *message =
						(tau_ai_message *)tau_vec_at(&prepared, i);
					tau_ai_message *stored =
						tau_agent__push_message(agent, message, err);

					if (stored == NULL) {
						rc = err != NULL ? err->code : TAU_ERR_NOMEM;
						tau_agent__free_messages(&prepared);
						tau_agent__free_messages(&pending);
						return rc;
					}
					emit_message(agent, TAU_AGENT_EVENT_MESSAGE_START, stored);
					emit_message(agent, TAU_AGENT_EVENT_MESSAGE_END, stored);
				}
				tau_agent__free_messages(&prepared);
			}
			if (pending.len != 0) {
				rc = inject_pending(agent, &pending, err);
				if (rc != TAU_OK) {
					return rc;
				}
			}
			assistant_index = agent->messages.len;
			rc = stream_assistant(agent, &assistant, err);
			if (rc != TAU_OK) {
				return rc;
			}
			if (assistant->stop_reason == TAU_AI_STOP_ERROR ||
				assistant->stop_reason == TAU_AI_STOP_ABORTED || agent->aborted) {
				if (agent->config.finish_turn != NULL) {
					(void)agent->config.finish_turn(agent, assistant, NULL, 0,
													agent->config.finish_turn_ctx);
				}
				emit_turn_end(agent, assistant, NULL, 0);
				emit_agent_end(agent, first_new);
				return TAU_OK;
			}
			rc = execute_tool_batch(agent, assistant, &tool_result_start, &tool_result_count,
									&terminate, err);
			if (rc != TAU_OK) {
				return rc;
			}
			assistant = (const tau_ai_message *)tau_vec_at(&agent->messages, assistant_index);
			if (tool_result_count != 0) {
				tool_results = (const tau_ai_message *)tau_vec_at(&agent->messages,
																  tool_result_start);
			}
			has_more = tool_result_count != 0 && !terminate;
			last_completed = true;
			last_assistant_index = assistant_index;
			last_tool_start = tool_result_start;
			last_tool_count = tool_result_count;
			if (agent->config.finish_turn != NULL) {
				decision = agent->config.finish_turn(agent, assistant, tool_results,
													 tool_result_count,
													 agent->config.finish_turn_ctx);
			}
			emit_turn_end(agent, assistant, tool_results, tool_result_count);
			if (agent->aborted || decision == TAU_AGENT_TURN_END) {
				emit_agent_end(agent, first_new);
				return TAU_OK;
			}
			explicit_continue = decision == TAU_AGENT_TURN_CONTINUE;
			tau_agent__free_messages(&pending);
			rc = tau_agent__take_queue(agent, &agent->steering,
									   agent->config.steering_mode, &pending, err);
			if (rc != TAU_OK) {
				return rc;
			}
			if (has_more || pending.len != 0) {
				explicit_continue = false;
			}
		}
		tau_agent__free_messages(&pending);
		rc = tau_agent__take_queue(agent, &agent->follow_up, agent->config.follow_up_mode,
								   &pending, err);
		if (rc != TAU_OK) {
			return rc;
		}
		if (pending.len != 0) {
			explicit_continue = false;
			continue;
		}
		tau_agent__free_messages(&pending);
		if (explicit_continue) {
			explicit_continue = false;
			rc = tau_agent__take_queue(agent, &agent->steering,
									   agent->config.steering_mode, &pending, err);
			if (rc != TAU_OK) {
				return rc;
			}
			if (pending.len != 0) {
				continue;
			}
			tau_agent__free_messages(&pending);
			continue;
		}
		break;
	}
	emit_agent_end(agent, first_new);
	return TAU_OK;
}

static int prepare_prompts(const tau_ai_message *prompts, size_t prompt_len, tau_vec *out,
						   tau_err *err) {
	size_t i;

	if (tau_vec_init(out, sizeof(tau_ai_message), err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	for (i = 0; i < prompt_len; i++) {
		tau_ai_message *slot = (tau_ai_message *)tau_vec_push(out, err);
		if (slot == NULL) {
			tau_agent__free_messages(out);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		if (tau_ai_message_copy(slot, &prompts[i], err) != TAU_OK) {
			out->len--;
			memset(slot, 0, sizeof(*slot));
			tau_agent__free_messages(out);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	return TAU_OK;
}

int tau_agent__loop(tau_agent *agent, const tau_ai_message *prompts, size_t prompt_len,
					bool skip_initial_steering, tau_err *err) {
	tau_vec pending_prompts;
	size_t first_new;
	size_t i;
	int rc;

	if (agent == NULL || prompts == NULL || prompt_len == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "prompts are required");
		return TAU_ERR_INVALID;
	}
	if (agent->streaming) {
		tau_err_set(err, TAU_ERR_STATE, "agent", "agent is already streaming");
		return TAU_ERR_STATE;
	}
	rc = prepare_prompts(prompts, prompt_len, &pending_prompts, err);
	if (rc != TAU_OK) {
		return rc;
	}
	first_new = agent->messages.len;
	agent->streaming = true;
	agent->aborted = false;
	tau_err_clear(&agent->error);
	emit_agent_start(agent);
	emit_turn_start(agent);
	for (i = 0; i < pending_prompts.len; i++) {
		tau_ai_message *message = (tau_ai_message *)tau_vec_at(&pending_prompts, i);
		tau_ai_message *stored = tau_agent__push_message(agent, message, err);
		if (stored == NULL) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			tau_agent__free_messages(&pending_prompts);
			agent->streaming = false;
			return rc;
		}
		emit_message(agent, TAU_AGENT_EVENT_MESSAGE_START, stored);
		emit_message(agent, TAU_AGENT_EVENT_MESSAGE_END, stored);
	}
	tau_agent__free_messages(&pending_prompts);
	rc = run_loop(agent, first_new, skip_initial_steering, err);
	agent->streaming = false;
	if (rc != TAU_OK) {
		tau_agent__set_error(agent, err);
	} else {
		tau_err_clear(&agent->error);
	}
	return rc;
}

int tau_agent_loop(tau_agent *agent, const tau_ai_message *prompts, size_t prompt_len,
				   tau_err *err) {
	return tau_agent__loop(agent, prompts, prompt_len, false, err);
}

int tau_agent_loop_continue(tau_agent *agent, tau_err *err) {
	size_t first_new;
	int rc;

	if (agent == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null agent");
		return TAU_ERR_INVALID;
	}
	if (agent->streaming) {
		tau_err_set(err, TAU_ERR_STATE, "agent", "agent is already streaming");
		return TAU_ERR_STATE;
	}
	if (agent->messages.len == 0) {
		tau_err_set(err, TAU_ERR_STATE, "agent", "Cannot continue: no messages in context");
		return TAU_ERR_STATE;
	}
	{
		size_t i;
		bool has_non_system = false;
		const tau_ai_message *last =
			(const tau_ai_message *)tau_vec_at(&agent->messages, agent->messages.len - 1);

		for (i = 0; i < agent->messages.len; i++) {
			const tau_ai_message *message =
				(const tau_ai_message *)tau_vec_at(&agent->messages, i);
			if (message->role != TAU_AI_ROLE_SYSTEM) {
				has_non_system = true;
				break;
			}
		}
		if (!has_non_system) {
			tau_err_set(err, TAU_ERR_STATE, "agent", "No messages to continue from");
			return TAU_ERR_STATE;
		}
		if (last->role == TAU_AI_ROLE_ASSISTANT) {
			tau_err_set(err, TAU_ERR_STATE, "agent",
						"Cannot continue from message role: assistant");
			return TAU_ERR_STATE;
		}
	}
	first_new = agent->messages.len;
	agent->streaming = true;
	agent->aborted = false;
	tau_err_clear(&agent->error);
	emit_agent_start(agent);
	emit_turn_start(agent);
	rc = run_loop(agent, first_new, false, err);
	agent->streaming = false;
	if (rc != TAU_OK) {
		tau_agent__set_error(agent, err);
	} else {
		tau_err_clear(&agent->error);
	}
	return rc;
}
