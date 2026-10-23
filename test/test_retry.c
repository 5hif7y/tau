#include "ai/retry.h"
#include "test.h"

#include <string.h>

static bool message_retryable(const char *error) {
	tau_ai_message message;
	bool retryable;

	tau_ai_message_init(&message, TAU_AI_ROLE_ASSISTANT, 0);
	TAU_CHECK_INT_EQ(tau_ai_message_set_error(&message, error, NULL), TAU_OK);
	message.stop_reason = TAU_AI_STOP_ERROR;
	retryable = tau_ai_retry_is_retryable_message(&message);
	tau_ai_message_free(&message);
	return retryable;
}

static void test_headers(void) {
	tau_ai_retry_headers headers;

	tau_ai_retry_headers_reset(&headers);
	tau_ai_retry_headers_capture(&headers, "Retry-After-MS: 1250\r\n", 22);
	tau_ai_retry_headers_capture(&headers, "retry-after: 3\r\n", 16);
	tau_ai_retry_headers_capture(&headers, "X-Should-Retry: false\r\n", 23);
	TAU_CHECK_STR_EQ(headers.retry_after_ms, "1250");
	TAU_CHECK_STR_EQ(headers.retry_after, "3");
	TAU_CHECK_STR_EQ(headers.should_retry, "false");
	TAU_CHECK(!tau_ai_retry_allowed(500, &headers));
}

static void test_status(void) {
	tau_ai_retry_headers headers;

	tau_ai_retry_headers_reset(&headers);
	TAU_CHECK(tau_ai_retry_status(408));
	TAU_CHECK(tau_ai_retry_status(409));
	TAU_CHECK(tau_ai_retry_status(429));
	TAU_CHECK(tau_ai_retry_status(500));
	TAU_CHECK(tau_ai_retry_status(524));
	TAU_CHECK(!tau_ai_retry_status(400));
	TAU_CHECK(!tau_ai_retry_status(401));
	TAU_CHECK(!tau_ai_retry_status(404));
	TAU_CHECK(tau_ai_retry_allowed(503, &headers));
	TAU_CHECK(!tau_ai_retry_allowed(400, &headers));
	headers.should_retry[0] = '\0';
	(void)strcpy(headers.should_retry, "true");
	TAU_CHECK(tau_ai_retry_allowed(400, &headers));
	(void)strcpy(headers.should_retry, "false");
	TAU_CHECK(!tau_ai_retry_allowed(503, &headers));
}

static void test_delay(void) {
	tau_ai_retry_headers headers;
	tau_err err;
	uint32_t delay = 0;

	tau_ai_retry_headers_reset(&headers);
	TAU_CHECK_INT_EQ(tau_ai_retry_delay_ms(&headers, 0, 0, &delay, &err), TAU_OK);
	TAU_CHECK_INT_EQ(delay, 500);
	TAU_CHECK_INT_EQ(tau_ai_retry_delay_ms(&headers, 3, 0, &delay, &err), TAU_OK);
	TAU_CHECK_INT_EQ(delay, 4000);
	TAU_CHECK_INT_EQ(tau_ai_retry_delay_ms(&headers, 10, 0, &delay, &err), TAU_OK);
	TAU_CHECK_INT_EQ(delay, 8000);

	(void)strcpy(headers.retry_after_ms, "1250");
	TAU_CHECK_INT_EQ(tau_ai_retry_delay_ms(&headers, 0, 0, &delay, &err), TAU_OK);
	TAU_CHECK_INT_EQ(delay, 1250);

	headers.retry_after_ms[0] = '\0';
	(void)strcpy(headers.retry_after, "2");
	TAU_CHECK_INT_EQ(tau_ai_retry_delay_ms(&headers, 0, 0, &delay, &err), TAU_OK);
	TAU_CHECK_INT_EQ(delay, 2000);

	(void)strcpy(headers.retry_after, "1000");
	TAU_CHECK_INT_EQ(tau_ai_retry_delay_ms(&headers, 0, 1000, &delay, &err), TAU_ERR_PROVIDER);
	TAU_CHECK_STR_EQ(err.domain, "ai-retry");
	TAU_CHECK(strstr(err.message, "Server requested 1000s retry delay (max: 1s)") != NULL);

	TAU_CHECK_INT_EQ(tau_ai_retry_delay_ms(&headers, 0, TAU_AI_RETRY_NO_DELAY_CAP, &delay, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(delay, 1000000);
}

static void test_classification(void) {
	TAU_CHECK(message_retryable("overloaded_error"));
	TAU_CHECK(message_retryable("rate limit exceeded"));
	TAU_CHECK(message_retryable("HTTP 503 from upstream"));
	TAU_CHECK(message_retryable("The stream ended before message_stop"));
	TAU_CHECK(message_retryable("You can retry your request."));
	TAU_CHECK(message_retryable("ResourceExhausted: worker limit"));
	TAU_CHECK(message_retryable("subscription_sharing_usage_unavailable"));
	TAU_CHECK(!message_retryable("invalid x-api-key"));
	TAU_CHECK(!message_retryable("429 quota exceeded"));
	TAU_CHECK(!message_retryable("insufficient_quota"));
	TAU_CHECK(!message_retryable("401 req_011CU503xyz"));
	TAU_CHECK(!message_retryable("400 image exceeds 5316784 bytes"));
	TAU_CHECK(!message_retryable("subscription_sharing_usage_limit_exceeded"));
}

static void test_agent_delay(void) {
	TAU_CHECK_INT_EQ(tau_ai_retry_agent_delay_ms(2000, 0, 6), 60000);
	TAU_CHECK_INT_EQ(tau_ai_retry_agent_delay_ms(2000, 5000, 5), 5000);
	TAU_CHECK_INT_EQ(tau_ai_retry_agent_delay_ms(2000, 0, 3), 8000);
	TAU_CHECK_INT_EQ(tau_ai_retry_agent_delay_ms(10, 15, 4), 15);
	TAU_CHECK_INT_EQ(tau_ai_retry_agent_delay_ms(10, 15, 0), 0);
}

int main(void) {
	test_headers();
	test_status();
	test_delay();
	test_classification();
	test_agent_delay();
	TAU_TEST_REPORT("test_retry");
}
