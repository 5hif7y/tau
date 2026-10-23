#ifndef TAU_AI_RETRY_H
#define TAU_AI_RETRY_H

#include <stdbool.h>
#include <stdint.h>

#include "ai/types.h"
#include "core/err.h"

#define TAU_AI_RETRY_DEFAULT_MAX_DELAY_MS 60000u
#define TAU_AI_RETRY_NO_DELAY_CAP UINT32_MAX

/*
 * Response headers that influence provider retries. The buffers are
 * fixed-size because headers are only needed while deciding whether to retry.
 */
typedef struct {
	char retry_after_ms[64];
	char retry_after[128];
	char should_retry[16];
} tau_ai_retry_headers;

void tau_ai_retry_headers_reset(tau_ai_retry_headers *headers);
void tau_ai_retry_headers_capture(tau_ai_retry_headers *headers, const char *line, size_t len);

/* Retryable HTTP statuses used by the OpenAI and Anthropic SDKs. */
bool tau_ai_retry_status(long status);

/*
 * Returns true when a response may be retried. `x-should-retry: true/false`
 * overrides the status classification, matching the SDK behavior.
 */
bool tau_ai_retry_allowed(long status, const tau_ai_retry_headers *headers);

/*
 * Computes the delay before a retry. `retry_index` is zero-based. Server
 * hints (`retry-after-ms`, then `retry-after`) take precedence over the
 * exponential fallback. A server-requested delay above `max_delay_ms` is a
 * terminal error; pass TAU_AI_RETRY_NO_DELAY_CAP to disable the cap.
 */
int tau_ai_retry_delay_ms(const tau_ai_retry_headers *headers, unsigned retry_index,
						  uint32_t max_delay_ms, uint32_t *delay_ms, tau_err *err);

/*
 * Classifies a completed assistant message for agent-level retries. This is
 * the C equivalent of pi's isRetryableAssistantError(), without regexes.
 */
bool tau_ai_retry_is_retryable_message(const tau_ai_message *message);

/* Exponential agent retry delay: base_delay_ms * 2^(attempt-1), capped. */
uint32_t tau_ai_retry_agent_delay_ms(uint32_t base_delay_ms, uint32_t max_delay_ms,
									 unsigned attempt);

#endif
