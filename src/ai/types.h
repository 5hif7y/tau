#ifndef TAU_AI_TYPES_H
#define TAU_AI_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

typedef enum {
	TAU_AI_ROLE_SYSTEM,
	TAU_AI_ROLE_USER,
	TAU_AI_ROLE_ASSISTANT,
	TAU_AI_ROLE_TOOL_RESULT
} tau_ai_role;

typedef enum {
	TAU_AI_CONTENT_TEXT,
	TAU_AI_CONTENT_THINKING,
	TAU_AI_CONTENT_IMAGE,
	TAU_AI_CONTENT_TOOL_CALL,
	TAU_AI_CONTENT_TOOL_RESULT
} tau_ai_content_type;

typedef enum {
	TAU_AI_STOP_PENDING,
	TAU_AI_STOP_STOP,
	TAU_AI_STOP_LENGTH,
	TAU_AI_STOP_TOOL_USE,
	TAU_AI_STOP_ERROR,
	TAU_AI_STOP_ABORTED
} tau_ai_stop_reason;

typedef struct tau_ai_content {
	tau_ai_content_type type;
	char *text;
	size_t text_len;
	char *signature;
	char *mime_type;
	unsigned char *data;
	size_t data_len;
	char *tool_call_id;
	char *tool_name;
	char *arguments_json;
	/* Structured content parts for a tool result (text/image). */
	struct tau_ai_content *parts;
	size_t part_len;
	size_t part_cap;
	bool is_error;
} tau_ai_content;

typedef struct {
	uint64_t input;
	uint64_t output;
	uint64_t cache_read;
	uint64_t cache_write;
	double cost_input;
	double cost_output;
	double cost_cache_read;
	double cost_cache_write;
	double cost_total;
} tau_ai_usage;

typedef struct {
	tau_ai_role role;
	tau_ai_content *content;
	size_t content_len;
	size_t content_cap;
	char *provider;
	char *model;
	char *response_id;
	char *error_message;
	tau_ai_usage usage;
	tau_ai_stop_reason stop_reason;
	int64_t timestamp_ms;
} tau_ai_message;

typedef enum {
	TAU_AI_EVENT_START,
	TAU_AI_EVENT_TEXT_START,
	TAU_AI_EVENT_TEXT_DELTA,
	TAU_AI_EVENT_TEXT_END,
	TAU_AI_EVENT_THINKING_START,
	TAU_AI_EVENT_THINKING_DELTA,
	TAU_AI_EVENT_THINKING_END,
	TAU_AI_EVENT_TOOLCALL_START,
	TAU_AI_EVENT_TOOLCALL_DELTA,
	TAU_AI_EVENT_TOOLCALL_END,
	TAU_AI_EVENT_DONE,
	TAU_AI_EVENT_ERROR
} tau_ai_event_type;

typedef struct {
	tau_ai_event_type type;
	size_t content_index;
	const char *delta;
	size_t delta_len;
	const char *text;
	size_t text_len;
	const tau_ai_content *tool_call;
	const tau_ai_message *partial;
	const tau_ai_message *message;
	tau_ai_stop_reason reason;
	const tau_err *error;
} tau_ai_event;

typedef struct {
	const char *name;
	const char *description;
	const char *parameters_json;
} tau_ai_tool;

typedef struct {
	const char *provider;
	const char *model;
	const tau_ai_message *messages;
	size_t message_len;
	const tau_ai_tool *tools;
	size_t tool_len;
	const char *system_prompt;
	const char *api_key;
	uint32_t max_tokens;
	double temperature;
	bool has_temperature;
	const char *thinking_level;
	uint32_t timeout_ms;
	unsigned max_retries;
	uint32_t max_retry_delay_ms;
	/* Optional cooperative cancellation, polled by transports and streams. */
	bool (*should_abort)(void *ctx);
	void *abort_ctx;
} tau_ai_request;

typedef void (*tau_ai_event_cb)(const tau_ai_event *event, void *ctx);

void tau_ai_content_init(tau_ai_content *content, tau_ai_content_type type);
void tau_ai_content_free(tau_ai_content *content);
int tau_ai_content_set_text(tau_ai_content *content, const char *text, size_t len, tau_err *err);
int tau_ai_content_set_thinking(tau_ai_content *content, const char *text, size_t len,
								const char *signature, tau_err *err);
int tau_ai_content_set_image(tau_ai_content *content, const char *mime_type,
							 const void *data, size_t len, tau_err *err);
int tau_ai_content_set_tool_call(tau_ai_content *content, const char *id, const char *name,
								 const char *arguments_json, tau_err *err);
int tau_ai_content_set_tool_result(tau_ai_content *content, const char *call_id,
								   const char *name, const char *text, size_t len,
								   bool is_error, tau_err *err);

void tau_ai_message_init(tau_ai_message *message, tau_ai_role role, int64_t timestamp_ms);
void tau_ai_message_free(tau_ai_message *message);
int tau_ai_message_copy(tau_ai_message *dst, const tau_ai_message *src, tau_err *err);
tau_ai_content *tau_ai_message_add(tau_ai_message *message, tau_ai_content_type type, tau_err *err);
tau_ai_content *tau_ai_content_add_part(tau_ai_content *content, tau_ai_content_type type,
										tau_err *err);
int tau_ai_message_set_meta(tau_ai_message *message, const char *provider, const char *model,
							tau_err *err);
int tau_ai_message_set_response_id(tau_ai_message *message, const char *response_id, tau_err *err);
int tau_ai_message_set_error(tau_ai_message *message, const char *text, tau_err *err);

const char *tau_ai_role_name(tau_ai_role role);
const char *tau_ai_stop_reason_name(tau_ai_stop_reason reason);
const char *tau_ai_event_type_name(tau_ai_event_type type);
const char *tau_ai_content_type_name(tau_ai_content_type type);

#endif
