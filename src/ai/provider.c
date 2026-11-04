#include "ai/provider.h"

#include <string.h>

#include "ai/anthropic.h"
#include "ai/openai.h"
#include "ai/openai_responses.h"

static int stream_anthropic(void *state, const tau_ai_request *request, const char *base_url,
							tau_ai_event_cb on_event, void *ctx, tau_err *err) {
	tau_ai_anthropic_options options;

	(void)state;
	memset(&options, 0, sizeof(options));
	options.model = request->model;
	options.api_key = request->api_key;
	options.base_url = base_url;
	options.system_prompt = request->system_prompt;
	options.messages = request->messages;
	options.message_len = request->message_len;
	options.tools = request->tools;
	options.tool_len = request->tool_len;
	options.max_tokens = request->max_tokens;
	options.temperature = request->temperature;
	options.has_temperature = request->has_temperature;
	options.thinking_level = request->thinking_level;
	options.on_event = on_event;
	options.ctx = ctx;
	options.timeout_ms = request->timeout_ms;
	options.max_retries = request->max_retries;
	options.max_retry_delay_ms = request->max_retry_delay_ms;
	options.should_abort = request->should_abort;
	options.abort_ctx = request->abort_ctx;
	return tau_ai_anthropic_stream(&options, err);
}

static int stream_openai(void *state, const tau_ai_request *request, const char *base_url,
						 tau_ai_event_cb on_event, void *ctx, tau_err *err) {
	tau_ai_openai_options options;

	(void)state;
	memset(&options, 0, sizeof(options));
	options.model = request->model;
	options.api_key = request->api_key;
	options.base_url = base_url;
	options.system_prompt = request->system_prompt;
	options.messages = request->messages;
	options.message_len = request->message_len;
	options.tools = request->tools;
	options.tool_len = request->tool_len;
	options.max_tokens = request->max_tokens;
	options.temperature = request->temperature;
	options.has_temperature = request->has_temperature;
	options.thinking_level = request->thinking_level;
	options.on_event = on_event;
	options.ctx = ctx;
	options.timeout_ms = request->timeout_ms;
	options.max_retries = request->max_retries;
	options.max_retry_delay_ms = request->max_retry_delay_ms;
	options.should_abort = request->should_abort;
	options.abort_ctx = request->abort_ctx;
	return tau_ai_openai_stream(&options, err);
}

static int stream_openai_responses(void *state, const tau_ai_request *request,
								   const char *base_url, tau_ai_event_cb on_event, void *ctx,
								   tau_err *err) {
	tau_ai_openai_responses_options options;

	(void)state;
	memset(&options, 0, sizeof(options));
	options.model = request->model;
	options.api_key = request->api_key;
	options.base_url = base_url;
	options.system_prompt = request->system_prompt;
	options.messages = request->messages;
	options.message_len = request->message_len;
	options.tools = request->tools;
	options.tool_len = request->tool_len;
	options.max_tokens = request->max_tokens;
	options.temperature = request->temperature;
	options.has_temperature = request->has_temperature;
	options.thinking_level = request->thinking_level;
	options.on_event = on_event;
	options.ctx = ctx;
	options.timeout_ms = request->timeout_ms;
	options.max_retries = request->max_retries;
	options.max_retry_delay_ms = request->max_retry_delay_ms;
	options.should_abort = request->should_abort;
	options.abort_ctx = request->abort_ctx;
	return tau_ai_openai_responses_stream(&options, err);
}

static int stream_faux(void *state, const tau_ai_request *request, const char *base_url,
					   tau_ai_event_cb on_event, void *ctx, tau_err *err) {
	(void)base_url;
	return tau_ai_faux_stream((tau_ai_faux *)state, request, on_event, ctx, err);
}

static const tau_ai_provider providers[] = {
	{"anthropic-messages", NULL, stream_anthropic},
	{"openai-completions", NULL, stream_openai},
	{"openai-responses", NULL, stream_openai_responses},
};

const tau_ai_provider *tau_ai_provider_find(const char *api) {
	size_t i;

	if (api == NULL) {
		return NULL;
	}
	for (i = 0; i < sizeof(providers) / sizeof(providers[0]); i++) {
		if (strcmp(api, providers[i].api) == 0) {
			return &providers[i];
		}
	}
	return NULL;
}

tau_ai_provider tau_ai_provider_faux(tau_ai_faux *faux) {
	tau_ai_provider provider;

	provider.api = "faux";
	provider.state = faux;
	provider.stream = stream_faux;
	return provider;
}

int tau_ai_provider_stream(const tau_ai_provider *provider, const tau_ai_request *request,
						   const char *base_url, tau_ai_event_cb on_event, void *ctx,
						   tau_err *err) {
	if (provider == NULL || provider->stream == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-provider", "unknown provider");
		return TAU_ERR_INVALID;
	}
	if (request == NULL || on_event == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-provider", "missing request or callback");
		return TAU_ERR_INVALID;
	}
	return provider->stream(provider->state, request, base_url, on_event, ctx, err);
}
