#include "agent/agent.h"

#include <stdlib.h>
#include <string.h>

#include "agent/internal.h"
#include "agent/loop.h"
#include "platform/time.h"

static char *dup_cstr(const char *text, tau_err *err) {
	size_t len;
	char *copy;

	if (text == NULL) {
		return NULL;
	}
	len = strlen(text);
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "agent", "out of memory");
		return NULL;
	}
	memcpy(copy, text, len + 1);
	return copy;
}

static void free_message_at(tau_ai_message *message) {
	if (message != NULL) {
		tau_ai_message_free(message);
	}
}

void tau_agent__free_messages(tau_vec *messages) {
	size_t i;

	if (messages == NULL) {
		return;
	}
	for (i = 0; i < messages->len; i++) {
		free_message_at((tau_ai_message *)tau_vec_at(messages, i));
	}
	tau_vec_free(messages);
}

tau_ai_message *tau_agent__push_message(tau_agent *agent, tau_ai_message *message, tau_err *err) {
	tau_ai_message *slot;
	tau_ai_message context_copy;
	bool copied_to_context = false;

	if (agent->context_active) {
		if (tau_ai_message_copy(&context_copy, message, err) != TAU_OK) {
			return NULL;
		}
		slot = (tau_ai_message *)tau_vec_push(&agent->context, err);
		if (slot == NULL) {
			tau_ai_message_free(&context_copy);
			return NULL;
		}
		*slot = context_copy;
		memset(&context_copy, 0, sizeof(context_copy));
		copied_to_context = true;
	}
	slot = (tau_ai_message *)tau_vec_push(&agent->messages, err);
	if (slot == NULL) {
		if (copied_to_context && agent->context.len != 0) {
			tau_ai_message *last =
				(tau_ai_message *)tau_vec_at(&agent->context, agent->context.len - 1);

			tau_ai_message_free(last);
			memset(last, 0, sizeof(*last));
			agent->context.len--;
		}
		return NULL;
	}
	*slot = *message;
	memset(message, 0, sizeof(*message));
	return slot;
}

int tau_agent__replace_context(tau_agent *agent, const tau_ai_message *messages, size_t len,
							   tau_err *err) {
	tau_vec next;
	size_t i;
	int rc;

	if (len != 0 && messages == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "context messages pointer is null");
		return TAU_ERR_INVALID;
	}
	rc = tau_vec_init(&next, sizeof(tau_ai_message), err);
	if (rc != TAU_OK) {
		return rc;
	}
	for (i = 0; i < len; i++) {
		tau_ai_message *slot = (tau_ai_message *)tau_vec_push(&next, err);

		if (slot == NULL) {
			tau_agent__free_messages(&next);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		rc = tau_ai_message_copy(slot, &messages[i], err);
		if (rc != TAU_OK) {
			next.len--;
			memset(slot, 0, sizeof(*slot));
			tau_agent__free_messages(&next);
			return rc;
		}
	}
	tau_agent__free_messages(&agent->context);
	agent->context = next;
	agent->context_active = true;
	return TAU_OK;
}

static int push_queue(tau_vec *queue, const tau_ai_message *message, tau_err *err) {
	tau_ai_message *slot;
	int rc;

	slot = (tau_ai_message *)tau_vec_push(queue, err);
	if (slot == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	rc = tau_ai_message_copy(slot, message, err);
	if (rc != TAU_OK) {
		queue->len--;
		memset(slot, 0, sizeof(*slot));
		return rc;
	}
	return TAU_OK;
}

static void queue_remove_first(tau_vec *queue, tau_ai_message *out) {
	tau_ai_message *items = (tau_ai_message *)queue->data;

	*out = items[0];
	queue->len--;
	if (queue->len != 0) {
		memmove(&items[0], &items[1], queue->len * sizeof(*items));
	}
	memset(&items[queue->len], 0, sizeof(*items));
}

int tau_agent__take_queue(tau_agent *agent, tau_vec *queue, tau_agent_queue_mode mode,
						  tau_vec *out, tau_err *err) {
	size_t count;
	size_t i;

	(void)agent;
	if (tau_vec_init(out, sizeof(tau_ai_message), err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	count = queue->len;
	if (mode == TAU_AGENT_QUEUE_ONE_AT_A_TIME && count > 1) {
		count = 1;
	}
	for (i = 0; i < count; i++) {
		tau_ai_message message;
		tau_ai_message *slot;

		memset(&message, 0, sizeof(message));
		queue_remove_first(queue, &message);
		slot = (tau_ai_message *)tau_vec_push(out, err);
		if (slot == NULL) {
			tau_ai_message_free(&message);
			tau_agent__free_messages(out);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		*slot = message;
	}
	return TAU_OK;
}

void tau_agent__emit(tau_agent *agent, const tau_agent_event *event) {
	if (agent != NULL && agent->config.on_event != NULL) {
		agent->config.on_event(event, agent->config.event_ctx);
	}
}

void tau_agent__set_error(tau_agent *agent, const tau_err *err) {
	if (agent == NULL) {
		return;
	}
	if (err != NULL) {
		agent->error = *err;
	} else {
		tau_err_clear(&agent->error);
	}
}

static void free_tools(tau_agent *agent) {
	size_t i;

	if (agent->tool_storage != NULL) {
		for (i = 0; i < agent->tool_len * 3; i++) {
			free(agent->tool_storage[i]);
		}
	}
	free(agent->tool_storage);
	free(agent->tools);
	free(agent->declarations);
	agent->tool_storage = NULL;
	agent->tools = NULL;
	agent->declarations = NULL;
	agent->tool_len = 0;
	agent->declaration_len = 0;
	agent->config.tools = NULL;
	agent->config.tool_len = 0;
}

int tau_agent__set_tools(tau_agent *agent, const tau_agent_tool *tools, size_t tool_len,
						 tau_err *err) {
	tau_agent_tool *new_tools;
	char **new_storage;
	tau_ai_tool *new_declarations;
	size_t i;

	if (tool_len != 0 && tools == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "tools pointer is null");
		return TAU_ERR_INVALID;
	}
	if (tool_len > SIZE_MAX / sizeof(*new_tools) || tool_len > SIZE_MAX / 3 ||
		tool_len > SIZE_MAX / sizeof(*new_declarations)) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "too many tools");
		return TAU_ERR_INVALID;
	}
	for (i = 0; i < tool_len; i++) {
		if (tools[i].name == NULL || tools[i].name[0] == '\0' ||
			(tools[i].execute == NULL && tools[i].start == NULL)) {
			tau_err_set(err, TAU_ERR_INVALID, "agent",
						"tool %zu requires a name and execute or start callback", i);
			return TAU_ERR_INVALID;
		}
	}
	if (tool_len == 0) {
		free_tools(agent);
		return TAU_OK;
	}

	new_tools = (tau_agent_tool *)calloc(tool_len, sizeof(*new_tools));
	new_storage = (char **)calloc(tool_len * 3, sizeof(*new_storage));
	new_declarations = (tau_ai_tool *)calloc(tool_len, sizeof(*new_declarations));
	if (new_tools == NULL || new_storage == NULL || new_declarations == NULL) {
		free(new_tools);
		free(new_storage);
		free(new_declarations);
		tau_err_set(err, TAU_ERR_NOMEM, "agent", "out of memory copying tools");
		return TAU_ERR_NOMEM;
	}
	memcpy(new_tools, tools, tool_len * sizeof(*new_tools));
	for (i = 0; i < tool_len; i++) {
		char **storage = &new_storage[i * 3];

		storage[0] = dup_cstr(tools[i].name, err);
		storage[1] = dup_cstr(tools[i].description, err);
		storage[2] = dup_cstr(tools[i].parameters_json, err);
		if ((tools[i].name != NULL && storage[0] == NULL) ||
			(tools[i].description != NULL && storage[1] == NULL) ||
			(tools[i].parameters_json != NULL && storage[2] == NULL)) {
			size_t j;

			for (j = 0; j < tool_len * 3; j++) {
				free(new_storage[j]);
			}
			free(new_storage);
			free(new_tools);
			free(new_declarations);
			return TAU_ERR_NOMEM;
		}
		new_tools[i].name = storage[0];
		new_tools[i].description = storage[1];
		new_tools[i].parameters_json = storage[2];
		new_declarations[i].name = storage[0];
		new_declarations[i].description = storage[1];
		new_declarations[i].parameters_json = storage[2];
	}

	free_tools(agent);
	agent->tools = new_tools;
	agent->tool_storage = new_storage;
	agent->declarations = new_declarations;
	agent->tool_len = tool_len;
	agent->declaration_len = tool_len;
	agent->config.tools = agent->tools;
	agent->config.tool_len = tool_len;
	return TAU_OK;
}

tau_agent *tau_agent_new(const tau_agent_config *config, tau_err *err) {
	tau_agent *agent;

	if (config == NULL || config->on_event == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "config and event callback are required");
		return NULL;
	}
	if (config->model == NULL || config->model[0] == '\0') {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "model is required");
		return NULL;
	}
	if (config->stream == NULL &&
		(config->provider == NULL || config->provider->stream == NULL)) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "provider or stream function is required");
		return NULL;
	}
	if (config->tool_len != 0 && config->tools == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "tools pointer is null");
		return NULL;
	}
	if (config->tool_len > SIZE_MAX / sizeof(tau_agent_tool) ||
		config->tool_len > SIZE_MAX / 3) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "too many tools");
		return NULL;
	}
	if (config->tools != NULL) {
		size_t i;

		for (i = 0; i < config->tool_len; i++) {
			if (config->tools[i].name == NULL || config->tools[i].name[0] == '\0' ||
				(config->tools[i].execute == NULL && config->tools[i].start == NULL)) {
				tau_err_set(err, TAU_ERR_INVALID, "agent",
							"tool %zu requires a name and execute or start callback", i);
				return NULL;
			}
		}
	}
	agent = (tau_agent *)calloc(1, sizeof(*agent));
	if (agent == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "agent", "out of memory");
		return NULL;
	}
	agent->config = *config;
	agent->base_url = dup_cstr(config->base_url, err);
	agent->api_key = dup_cstr(config->api_key, err);
	agent->model = dup_cstr(config->model, err);
	agent->system_prompt = dup_cstr(config->system_prompt, err);
	agent->thinking_level = dup_cstr(config->thinking_level, err);
	if ((config->base_url != NULL && agent->base_url == NULL) ||
		(config->api_key != NULL && agent->api_key == NULL) || agent->model == NULL ||
		(config->system_prompt != NULL && agent->system_prompt == NULL) ||
		(config->thinking_level != NULL && agent->thinking_level == NULL)) {
		tau_agent_free(agent);
		return NULL;
	}
	agent->config.base_url = agent->base_url;
	agent->config.api_key = agent->api_key;
	agent->config.model = agent->model;
	agent->config.system_prompt = agent->system_prompt;
	agent->config.thinking_level = agent->thinking_level;
	if (tau_agent__set_tools(agent, config->tools, config->tool_len, err) != TAU_OK) {
		tau_agent_free(agent);
		return NULL;
	}
	if (tau_vec_init(&agent->messages, sizeof(tau_ai_message), err) != TAU_OK ||
		tau_vec_init(&agent->context, sizeof(tau_ai_message), err) != TAU_OK ||
		tau_vec_init(&agent->steering, sizeof(tau_ai_message), err) != TAU_OK ||
		tau_vec_init(&agent->follow_up, sizeof(tau_ai_message), err) != TAU_OK) {
		tau_agent_free(agent);
		return NULL;
	}
	tau_err_clear(&agent->error);
	return agent;
}

void tau_agent_free(tau_agent *agent) {
	if (agent == NULL) {
		return;
	}
	tau_agent__free_messages(&agent->messages);
	tau_agent__free_messages(&agent->context);
	tau_agent__free_messages(&agent->steering);
	tau_agent__free_messages(&agent->follow_up);
	free(agent->base_url);
	free(agent->api_key);
	free(agent->model);
	free(agent->system_prompt);
	free(agent->thinking_level);
	free_tools(agent);
	free(agent);
}

int tau_agent_prompt(tau_agent *agent, const char *text, tau_err *err) {
	tau_ai_message message;
	tau_ai_content *content;
	int rc;

	if (agent == NULL || text == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null agent or prompt");
		return TAU_ERR_INVALID;
	}
	tau_ai_message_init(&message, TAU_AI_ROLE_USER, (int64_t)tau_wall_ms());
	content = tau_ai_message_add(&message, TAU_AI_CONTENT_TEXT, err);
	if (content == NULL) {
		tau_ai_message_free(&message);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	rc = tau_ai_content_set_text(content, text, strlen(text), err);
	if (rc != TAU_OK) {
		tau_ai_message_free(&message);
		return rc;
	}
	rc = tau_agent_prompt_message(agent, &message, err);
	tau_ai_message_free(&message);
	return rc;
}

int tau_agent_prompt_message(tau_agent *agent, const tau_ai_message *message, tau_err *err) {
	if (agent == NULL || message == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null agent or message");
		return TAU_ERR_INVALID;
	}
	if (agent->streaming) {
		tau_err_set(err, TAU_ERR_STATE, "agent", "agent is already streaming");
		return TAU_ERR_STATE;
	}
	return tau_agent_loop(agent, message, 1, err);
}

int tau_agent_continue(tau_agent *agent, tau_err *err) {
	tau_vec pending;
	int rc;

	if (agent == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null agent");
		return TAU_ERR_INVALID;
	}
	if (agent->streaming) {
		tau_err_set(err, TAU_ERR_STATE, "agent", "agent is already streaming");
		return TAU_ERR_STATE;
	}
	if (agent->messages.len != 0) {
		const tau_ai_message *last =
			(const tau_ai_message *)tau_vec_at(&agent->messages, agent->messages.len - 1);

		if (last->role == TAU_AI_ROLE_ASSISTANT) {
			rc = tau_agent__take_queue(agent, &agent->steering,
									   agent->config.steering_mode, &pending, err);
			if (rc != TAU_OK) {
				return rc;
			}
			if (pending.len != 0) {
				rc = tau_agent__loop(agent, (const tau_ai_message *)pending.data,
									 pending.len, true, err);
				tau_agent__free_messages(&pending);
				return rc;
			}
			tau_agent__free_messages(&pending);
			rc = tau_agent__take_queue(agent, &agent->follow_up,
									   agent->config.follow_up_mode, &pending, err);
			if (rc != TAU_OK) {
				return rc;
			}
			if (pending.len != 0) {
				rc = tau_agent__loop(agent, (const tau_ai_message *)pending.data,
									 pending.len, false, err);
				tau_agent__free_messages(&pending);
				return rc;
			}
			tau_agent__free_messages(&pending);
		}
	}
	return tau_agent_loop_continue(agent, err);
}

void tau_agent_abort(tau_agent *agent) {
	if (agent != NULL) {
		agent->aborted = true;
	}
}

bool tau_agent_aborted(const tau_agent *agent) {
	return agent != NULL && agent->aborted;
}

bool tau_agent_is_streaming(const tau_agent *agent) {
	return agent != NULL && agent->streaming;
}

int tau_agent_steer(tau_agent *agent, const tau_ai_message *message, tau_err *err) {
	if (agent == NULL || message == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null agent or steering message");
		return TAU_ERR_INVALID;
	}
	return push_queue(&agent->steering, message, err);
}

int tau_agent_follow_up(tau_agent *agent, const tau_ai_message *message, tau_err *err) {
	if (agent == NULL || message == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null agent or follow-up message");
		return TAU_ERR_INVALID;
	}
	return push_queue(&agent->follow_up, message, err);
}

static void clear_queue(tau_vec *queue) {
	size_t i;

	for (i = 0; i < queue->len; i++) {
		free_message_at((tau_ai_message *)tau_vec_at(queue, i));
	}
	tau_vec_clear(queue);
}

void tau_agent_clear_queues(tau_agent *agent) {
	if (agent == NULL) {
		return;
	}
	clear_queue(&agent->steering);
	clear_queue(&agent->follow_up);
}

int tau_agent_append_messages(tau_agent *agent, const tau_ai_message *messages, size_t count,
							  tau_err *err) {
	size_t i;

	if (agent == NULL || (messages == NULL && count != 0)) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null agent or messages");
		return TAU_ERR_INVALID;
	}
	if (agent->streaming) {
		tau_err_set(err, TAU_ERR_STATE, "agent", "agent is already streaming");
		return TAU_ERR_STATE;
	}
	for (i = 0; i < count; i++) {
		tau_ai_message copy;
		tau_ai_message *stored;
		int rc = tau_ai_message_copy(&copy, &messages[i], err);

		if (rc != TAU_OK) {
			return rc;
		}
		stored = tau_agent__push_message(agent, &copy, err);
		if (stored == NULL) {
			tau_ai_message_free(&copy);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	return TAU_OK;
}

const tau_ai_message *tau_agent_messages(const tau_agent *agent) {
	if (agent == NULL || agent->messages.data == NULL) {
		return NULL;
	}
	return (const tau_ai_message *)agent->messages.data;
}

size_t tau_agent_message_count(const tau_agent *agent) {
	return agent != NULL ? agent->messages.len : 0;
}

const tau_err *tau_agent_error(const tau_agent *agent) {
	return agent != NULL ? &agent->error : NULL;
}

const tau_agent_config *tau_agent_config_get(const tau_agent *agent) {
	return agent != NULL ? &agent->config : NULL;
}

void tau_agent_tool_update(tau_agent *agent, const tau_agent_tool_call *call, const char *text,
						   size_t len) {
	tau_agent_tool_result partial;
	tau_agent_event event;
	char *copy = NULL;

	if (agent == NULL || call == NULL) {
		return;
	}
	if (text == NULL) {
		len = 0;
	}
	if (len != 0) {
		copy = (char *)malloc(len + 1);
		if (copy == NULL) {
			return;
		}
		memcpy(copy, text, len);
		copy[len] = '\0';
	}
	memset(&partial, 0, sizeof(partial));
	partial.text = copy;
	partial.text_len = len;
	memset(&event, 0, sizeof(event));
	event.type = TAU_AGENT_EVENT_TOOL_EXECUTION_UPDATE;
	event.tool_call = call;
	event.tool_result = &partial;
	tau_agent__emit(agent, &event);
	free(copy);
}
