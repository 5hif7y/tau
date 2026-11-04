#ifndef TAU_AI_OPENAI_RESPONSES_H
#define TAU_AI_OPENAI_RESPONSES_H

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
} tau_ai_openai_responses_options;

/*
 * Stream one OpenAI Responses API request. Implements the subset pi uses for
 * `openai-responses`: instructions + input items, function tools, text and
 * reasoning-summary deltas, function-call argument deltas and the terminal
 * `response.completed` / `response.incomplete` event.
 *
 * Reasoning items are not replayed on later turns: tau keeps only the tool
 * call id, while a stateless Responses conversation needs the paired
 * `rs_*`/`fc_*` item ids. Skipping them keeps multi-turn requests valid.
 */
int tau_ai_openai_responses_stream(const tau_ai_openai_responses_options *options, tau_err *err);

#endif
