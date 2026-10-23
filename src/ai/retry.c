#include "ai/retry.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define TAU_AI_RETRY_BASE_DELAY_MS 500u
#define TAU_AI_RETRY_MAX_BACKOFF_MS 8000u

static bool equals_ci(const char *a, const char *b) {
	return strcasecmp(a, b) == 0;
}

static void copy_trimmed(char *dst, size_t cap, const char *src, size_t len) {
	size_t start = 0;
	size_t end = len;

	while (start < end && isspace((unsigned char)src[start])) {
		start++;
	}
	while (end > start && isspace((unsigned char)src[end - 1])) {
		end--;
	}
	if (end - start >= cap) {
		end = start + cap - 1;
	}
	if (end > start) {
		memcpy(dst, src + start, end - start);
	}
	dst[end - start] = '\0';
}

void tau_ai_retry_headers_reset(tau_ai_retry_headers *headers) {
	if (headers == NULL) {
		return;
	}
	memset(headers, 0, sizeof(*headers));
}

void tau_ai_retry_headers_capture(tau_ai_retry_headers *headers, const char *line, size_t len) {
	const char *colon;
	const char *name;
	const char *value;
	size_t name_len;
	size_t value_len;

	if (headers == NULL || line == NULL) {
		return;
	}
	colon = (const char *)memchr(line, ':', len);
	if (colon == NULL) {
		return;
	}
	name = line;
	name_len = (size_t)(colon - line);
	value = colon + 1;
	value_len = len - name_len - 1;
	while (name_len != 0 && isspace((unsigned char)name[name_len - 1])) {
		name_len--;
	}
	if (name_len == 14 && strncasecmp(name, "retry-after-ms", 14) == 0) {
		copy_trimmed(headers->retry_after_ms, sizeof(headers->retry_after_ms), value, value_len);
	} else if (name_len == 11 && strncasecmp(name, "retry-after", 11) == 0) {
		copy_trimmed(headers->retry_after, sizeof(headers->retry_after), value, value_len);
	} else if (name_len == 14 && strncasecmp(name, "x-should-retry", 14) == 0) {
		copy_trimmed(headers->should_retry, sizeof(headers->should_retry), value, value_len);
	}
}

bool tau_ai_retry_status(long status) {
	return status == 408 || status == 409 || status == 429 || status >= 500;
}

bool tau_ai_retry_allowed(long status, const tau_ai_retry_headers *headers) {
	if (headers != NULL && headers->should_retry[0] != '\0') {
		if (equals_ci(headers->should_retry, "true")) {
			return true;
		}
		if (equals_ci(headers->should_retry, "false")) {
			return false;
		}
	}
	return tau_ai_retry_status(status);
}

static bool parse_delay_value(const char *text, double *value) {
	char *end = NULL;
	double parsed;

	if (text == NULL || text[0] == '\0') {
		return false;
	}
	parsed = strtod(text, &end);
	if (end == text || *end != '\0') {
		return false;
	}
	/* Reject NaN, infinities, and nonsensical negative delays. */
	if (!(parsed >= 0.0 && parsed <= 1.0e12)) {
		return false;
	}
	*value = parsed;
	return true;
}

int tau_ai_retry_delay_ms(const tau_ai_retry_headers *headers, unsigned retry_index,
						  uint32_t max_delay_ms, uint32_t *delay_ms, tau_err *err) {
	double requested;
	double delay;
	uint32_t cap;
	uint32_t exponent;
	uint64_t backoff;

	if (delay_ms == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-retry", "null delay output");
		return TAU_ERR_INVALID;
	}
	if (headers != NULL && parse_delay_value(headers->retry_after_ms, &requested)) {
		delay = requested;
	} else if (headers != NULL && parse_delay_value(headers->retry_after, &requested)) {
		delay = requested * 1000.0;
	} else {
		exponent = retry_index > 4 ? 4 : retry_index;
		backoff = (uint64_t)TAU_AI_RETRY_BASE_DELAY_MS << exponent;
		if (backoff > TAU_AI_RETRY_MAX_BACKOFF_MS) {
			backoff = TAU_AI_RETRY_MAX_BACKOFF_MS;
		}
		delay = (double)backoff;
	}
	if (!(delay >= 0.0 && delay <= 1.0e12)) {
		delay = TAU_AI_RETRY_MAX_BACKOFF_MS;
	}
	cap = max_delay_ms == 0 ? TAU_AI_RETRY_DEFAULT_MAX_DELAY_MS : max_delay_ms;
	if (cap != TAU_AI_RETRY_NO_DELAY_CAP && delay > (double)cap) {
		tau_err_set(err, TAU_ERR_PROVIDER, "ai-retry",
					"Server requested %lus retry delay (max: %lus)",
					(unsigned long)((delay + 999.0) / 1000.0), (unsigned long)((cap + 999u) / 1000u));
		return TAU_ERR_PROVIDER;
	}
	if (delay > (double)UINT32_MAX) {
		delay = (double)UINT32_MAX;
	}
	*delay_ms = (uint32_t)delay;
	return TAU_OK;
}

static bool contains_ci(const char *text, const char *needle) {
	size_t needle_len;
	const char *cursor;

	if (text == NULL || needle == NULL) {
		return false;
	}
	needle_len = strlen(needle);
	if (needle_len == 0) {
		return true;
	}
	for (cursor = text; *cursor != '\0'; cursor++) {
		if (strncasecmp(cursor, needle, needle_len) == 0) {
			return true;
		}
	}
	return false;
}

static bool contains_status_code(const char *text) {
	size_t i = 0;

	while (text[i] != '\0') {
		size_t start;
		size_t len;
		int value;

		if (!isdigit((unsigned char)text[i])) {
			i++;
			continue;
		}
		start = i;
		while (isdigit((unsigned char)text[i])) {
			i++;
		}
		len = i - start;
		if (len != 3) {
			continue;
		}
		if (start != 0 && isalnum((unsigned char)text[start - 1])) {
			continue;
		}
		if (text[i] != '\0' && isalnum((unsigned char)text[i])) {
			continue;
		}
		value = (text[start] - '0') * 100 + (text[start + 1] - '0') * 10 +
				(text[start + 2] - '0');
		if (value == 429 || value == 500 || value == 502 || value == 503 ||
			value == 504 || value == 520 || value == 524) {
			return true;
		}
	}
	return false;
}

static bool non_retryable(const char *text) {
	static const char *const patterns[] = {
		"gousagelimiterror",
		"freeusagelimiterror",
		"monthly usage limit reached",
		"available balance",
		"insufficient_quota",
		"out of budget",
		"quota exceeded",
		"billing",
		"subscription_sharing_usage_limit_exceeded",
		"subscription_sharing_workplace_individual_usage_limit_exceeded",
	};
	size_t i;

	for (i = 0; i < sizeof(patterns) / sizeof(patterns[0]); i++) {
		if (contains_ci(text, patterns[i])) {
			return true;
		}
	}
	return false;
}

static bool retryable_text(const char *text) {
	static const char *const patterns[] = {
		"overloaded",
		"server_busy",
		"servers are currently busy",
		"currently experiencing high demand",
		"model is at capacity",
		"rate limit",
		"rate_limit",
		"rate-limit",
		"ratelimit",
		"too many requests",
		"service unavailable",
		"temporarily unavailable",
		"server error",
		"internal error",
		"provider returned error",
		"upstream request failed",
		"upstream_stream_read_error",
		"stream was interrupted",
		"http/2 stream failed",
		"network error",
		"connection error",
		"connection refused",
		"connection lost",
		"other side closed",
		"fetch failed",
		"getaddrinfo",
		"enotfound",
		"eai_again",
		"upstream connect",
		"reset before headers",
		"socket hang up",
		"socket connection was closed",
		"timed out",
		"timeout",
		"terminated",
		"websocket closed",
		"websocket error",
		"ended without",
		"stream ended before message_stop",
		"stream ended before a terminal response event",
		"stream disconnected before completion",
		"pending stream has been canceled",
		"retry delay",
		"you can retry your request",
		"try your request again",
		"please retry your request",
		"resourceexhausted",
		"subscription_sharing_usage_unavailable",
		"subscription_sharing_user_unavailable",
	};
	size_t i;

	for (i = 0; i < sizeof(patterns) / sizeof(patterns[0]); i++) {
		if (contains_ci(text, patterns[i])) {
			return true;
		}
	}
	return contains_status_code(text);
}

bool tau_ai_retry_is_retryable_message(const tau_ai_message *message) {
	if (message == NULL || message->stop_reason != TAU_AI_STOP_ERROR ||
		message->error_message == NULL) {
		return false;
	}
	if (non_retryable(message->error_message)) {
		return false;
	}
	return retryable_text(message->error_message);
}

uint32_t tau_ai_retry_agent_delay_ms(uint32_t base_delay_ms, uint32_t max_delay_ms,
									 unsigned attempt) {
	uint64_t delay;
	unsigned shift;

	if (attempt == 0) {
		return 0;
	}
	shift = attempt - 1;
	if (shift > 31) {
		shift = 31;
	}
	delay = (uint64_t)base_delay_ms << shift;
	if (delay > UINT32_MAX) {
		delay = UINT32_MAX;
	}
	if (max_delay_ms == 0) {
		max_delay_ms = TAU_AI_RETRY_DEFAULT_MAX_DELAY_MS;
	}
	if (max_delay_ms != TAU_AI_RETRY_NO_DELAY_CAP && delay > max_delay_ms) {
		delay = max_delay_ms;
	}
	return (uint32_t)delay;
}
