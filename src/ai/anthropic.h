#ifndef TAU_AI_ANTHROPIC_H
#define TAU_AI_ANTHROPIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ai/types.h"
#include "core/err.h"

typedef struct {
	const char *model;
	const char *api_key;
	const char *base_url;
	const char *system_prompt;
	const tau_ai_message *messages;
	size_t message_len;
	const tau_ai_tool *tools;
	size_t tool_len;
	uint32_t max_tokens;
	double temperature;
	bool has_temperature;
	const char *thinking_level;
	tau_ai_event_cb on_event;
	void *ctx;
	uint32_t timeout_ms;
	unsigned max_retries;
	uint32_t max_retry_delay_ms;
	bool (*should_abort)(void *ctx);
	void *abort_ctx;
} tau_ai_anthropic_options;

int tau_ai_anthropic_stream(const tau_ai_anthropic_options *options, tau_err *err);

#endif
