#include "agent/types.h"

#include <stdlib.h>
#include <string.h>

static char *dup_n(const char *data, size_t len, tau_err *err) {
	char *copy;

	if (data == NULL && len != 0) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null string");
		return NULL;
	}
	if (len == (size_t)-1) {
		tau_err_set(err, TAU_ERR_NOMEM, "agent", "string is too large");
		return NULL;
	}
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "agent", "out of memory");
		return NULL;
	}
	if (len != 0) {
		memcpy(copy, data, len);
	}
	copy[len] = '\0';
	return copy;
}

void tau_agent_tool_result_init(tau_agent_tool_result *result) {
	if (result != NULL) {
		memset(result, 0, sizeof(*result));
	}
}

void tau_agent_tool_result_free(tau_agent_tool_result *result) {
	size_t i;

	if (result == NULL) {
		return;
	}
	for (i = 0; i < result->part_len; i++) {
		tau_ai_content_free(&result->parts[i]);
	}
	free(result->parts);
	free(result->text);
	free(result->details_json);
	memset(result, 0, sizeof(*result));
}

static tau_ai_content *add_part(tau_agent_tool_result *result, tau_ai_content_type type,
								tau_err *err) {
	tau_ai_content *next;
	size_t cap;

	if (result->part_len == result->part_cap) {
		cap = result->part_cap == 0 ? 4 : result->part_cap * 2;
		if (cap < result->part_cap || cap > ((size_t)-1) / sizeof(*next)) {
			tau_err_set(err, TAU_ERR_NOMEM, "agent", "tool result parts are too large");
			return NULL;
		}
		next = (tau_ai_content *)realloc(result->parts, cap * sizeof(*next));
		if (next == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "agent", "out of memory growing tool result parts");
			return NULL;
		}
		result->parts = next;
		result->part_cap = cap;
	}
	memset(&result->parts[result->part_len], 0, sizeof(result->parts[result->part_len]));
	result->parts[result->part_len].type = type;
	return &result->parts[result->part_len++];
}

int tau_agent_tool_result_set_text(tau_agent_tool_result *result, const char *text, size_t len,
								   tau_err *err) {
	char *copy;

	if (result == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null tool result");
		return TAU_ERR_INVALID;
	}
	copy = dup_n(text, len, err);
	if (copy == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	free(result->text);
	result->text = copy;
	result->text_len = len;
	return TAU_OK;
}

int tau_agent_tool_result_append_text(tau_agent_tool_result *result, const char *text, size_t len,
									  tau_err *err) {
	char *next;
	size_t total;

	if (result == NULL || (text == NULL && len != 0)) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "invalid tool result text");
		return TAU_ERR_INVALID;
	}
	if (len == 0) {
		return TAU_OK;
	}
	if (result->text_len > ((size_t)-1) - len - 1) {
		tau_err_set(err, TAU_ERR_NOMEM, "agent", "tool result is too large");
		return TAU_ERR_NOMEM;
	}
	total = result->text_len + len;
	next = (char *)realloc(result->text, total + 1);
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "agent", "out of memory growing tool result");
		return TAU_ERR_NOMEM;
	}
	memcpy(next + result->text_len, text, len);
	next[total] = '\0';
	result->text = next;
	result->text_len = total;
	return TAU_OK;
}

int tau_agent_tool_result_add_text(tau_agent_tool_result *result, const char *text, size_t len,
								   tau_err *err) {
	tau_ai_content *part;
	int rc;

	if (result == NULL || (text == NULL && len != 0)) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "invalid tool result text");
		return TAU_ERR_INVALID;
	}
	part = add_part(result, TAU_AI_CONTENT_TEXT, err);
	if (part == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	rc = tau_ai_content_set_text(part, text != NULL ? text : "", len, err);
	if (rc != TAU_OK) {
		result->part_len--;
		memset(part, 0, sizeof(*part));
	}
	return rc;
}

int tau_agent_tool_result_add_image(tau_agent_tool_result *result, const char *mime_type,
									const void *data, size_t len, tau_err *err) {
	tau_ai_content *part;
	int rc;

	if (result == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null tool result");
		return TAU_ERR_INVALID;
	}
	part = add_part(result, TAU_AI_CONTENT_IMAGE, err);
	if (part == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	rc = tau_ai_content_set_image(part, mime_type, data, len, err);
	if (rc != TAU_OK) {
		result->part_len--;
		memset(part, 0, sizeof(*part));
	}
	return rc;
}

int tau_agent_tool_result_set_details(tau_agent_tool_result *result, const char *json,
									  tau_err *err) {
	char *copy;

	if (result == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null tool result");
		return TAU_ERR_INVALID;
	}
	if (json == NULL) {
		free(result->details_json);
		result->details_json = NULL;
		return TAU_OK;
	}
	copy = dup_n(json, strlen(json), err);
	if (copy == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	free(result->details_json);
	result->details_json = copy;
	return TAU_OK;
}

int tau_agent_tool_result_set_error(tau_agent_tool_result *result, const char *text, size_t len,
									tau_err *err) {
	int rc = tau_agent_tool_result_set_text(result, text, len, err);

	if (rc == TAU_OK) {
		result->is_error = true;
	}
	return rc;
}

const char *tau_agent_event_type_name(tau_agent_event_type type) {
	switch (type) {
	case TAU_AGENT_EVENT_START:
		return "agent_start";
	case TAU_AGENT_EVENT_END:
		return "agent_end";
	case TAU_AGENT_EVENT_TURN_START:
		return "turn_start";
	case TAU_AGENT_EVENT_TURN_END:
		return "turn_end";
	case TAU_AGENT_EVENT_MESSAGE_START:
		return "message_start";
	case TAU_AGENT_EVENT_MESSAGE_UPDATE:
		return "message_update";
	case TAU_AGENT_EVENT_MESSAGE_END:
		return "message_end";
	case TAU_AGENT_EVENT_TOOL_EXECUTION_START:
		return "tool_execution_start";
	case TAU_AGENT_EVENT_TOOL_EXECUTION_UPDATE:
		return "tool_execution_update";
	case TAU_AGENT_EVENT_TOOL_EXECUTION_END:
		return "tool_execution_end";
	}
	return "unknown";
}

const char *tau_agent_turn_action_name(tau_agent_turn_action action) {
	switch (action) {
	case TAU_AGENT_TURN_DEFAULT:
		return "default";
	case TAU_AGENT_TURN_CONTINUE:
		return "continue";
	case TAU_AGENT_TURN_END:
		return "end";
	}
	return "unknown";
}
