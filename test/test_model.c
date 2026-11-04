#include "ai/model.h"
#include "test.h"

#include <string.h>

static void test_parse(void) {
	tau_ai_model_spec spec;
	tau_err err;

	TAU_CHECK_INT_EQ(tau_ai_model_parse("anthropic/claude-sonnet-4-5", &spec, &err), TAU_OK);
	TAU_CHECK_STR_EQ(spec.provider, "anthropic");
	TAU_CHECK_STR_EQ(spec.id, "claude-sonnet-4-5");
	TAU_CHECK(!spec.has_thinking);
	TAU_CHECK_STR_EQ(spec.thinking, "");

	TAU_CHECK_INT_EQ(tau_ai_model_parse("anthropic/claude-sonnet-4-5:high", &spec, &err), TAU_OK);
	TAU_CHECK_STR_EQ(spec.provider, "anthropic");
	TAU_CHECK_STR_EQ(spec.id, "claude-sonnet-4-5");
	TAU_CHECK(spec.has_thinking);
	TAU_CHECK_STR_EQ(spec.thinking, "high");

	TAU_CHECK_INT_EQ(tau_ai_model_parse("openrouter/anthropic/claude:low", &spec, &err), TAU_OK);
	TAU_CHECK_STR_EQ(spec.provider, "openrouter");
	TAU_CHECK_STR_EQ(spec.id, "anthropic/claude");
	TAU_CHECK_STR_EQ(spec.thinking, "low");

	TAU_CHECK_INT_EQ(tau_ai_model_parse("openai/gpt-5:free", &spec, &err), TAU_OK);
	TAU_CHECK_STR_EQ(spec.id, "gpt-5:free");
	TAU_CHECK(!spec.has_thinking);

	TAU_CHECK_INT_EQ(tau_ai_model_parse("openai/gpt-5:off", &spec, &err), TAU_OK);
	TAU_CHECK_STR_EQ(spec.id, "gpt-5");
	TAU_CHECK_STR_EQ(spec.thinking, "off");

	TAU_CHECK_INT_EQ(tau_ai_model_parse("deepseek/deepseek-flash:high", &spec, &err), TAU_OK);
	TAU_CHECK_STR_EQ(spec.provider, "deepseek");
	TAU_CHECK_STR_EQ(spec.id, "deepseek-flash");
	TAU_CHECK_STR_EQ(spec.thinking, "high");
}

static void test_parse_invalid(void) {
	tau_ai_model_spec spec;
	tau_err err;
	char long_provider[80];
	char long_id[160];
	char text[256];

	TAU_CHECK_INT_EQ(tau_ai_model_parse(NULL, &spec, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_model_parse("anthropic/model", NULL, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_model_parse("", &spec, &err), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_ai_model_parse("no-slash", &spec, &err), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_ai_model_parse("/model", &spec, &err), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_ai_model_parse("provider/", &spec, &err), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_ai_model_parse("provider/model:", &spec, &err), TAU_ERR_PARSE);
	TAU_CHECK_INT_EQ(tau_ai_model_parse("provider/:high", &spec, &err), TAU_ERR_PARSE);

	memset(long_provider, 'a', sizeof(long_provider) - 1);
	long_provider[sizeof(long_provider) - 1] = '\0';
	snprintf(text, sizeof(text), "%s/model", long_provider);
	TAU_CHECK_INT_EQ(tau_ai_model_parse(text, &spec, &err), TAU_ERR_PARSE);

	memset(long_id, 'b', sizeof(long_id) - 1);
	long_id[sizeof(long_id) - 1] = '\0';
	snprintf(text, sizeof(text), "provider/%s", long_id);
	TAU_CHECK_INT_EQ(tau_ai_model_parse(text, &spec, &err), TAU_ERR_PARSE);
}

static void test_thinking(void) {
	TAU_CHECK(tau_ai_thinking_level_valid("off"));
	TAU_CHECK(tau_ai_thinking_level_valid("minimal"));
	TAU_CHECK(tau_ai_thinking_level_valid("low"));
	TAU_CHECK(tau_ai_thinking_level_valid("medium"));
	TAU_CHECK(tau_ai_thinking_level_valid("high"));
	TAU_CHECK(tau_ai_thinking_level_valid("xhigh"));
	TAU_CHECK(tau_ai_thinking_level_valid("max"));
	TAU_CHECK(!tau_ai_thinking_level_valid("none"));
	TAU_CHECK(!tau_ai_thinking_level_valid(""));
	TAU_CHECK(!tau_ai_thinking_level_valid(NULL));
	TAU_CHECK_INT_EQ(tau_ai_thinking_level_count(), 7);
	TAU_CHECK_STR_EQ(tau_ai_thinking_level_at(0), "off");
	TAU_CHECK_STR_EQ(tau_ai_thinking_level_at(6), "max");
	TAU_CHECK(tau_ai_thinking_level_at(7) == NULL);
}

static void test_catalog(void) {
	const tau_ai_model *model;
	size_t count;

	count = tau_ai_catalog_count();
	TAU_CHECK(count >= 6);
	TAU_CHECK(tau_ai_catalog_default() == tau_ai_catalog_at(0));
	TAU_CHECK(tau_ai_catalog_at(count) == NULL);

	model = tau_ai_catalog_find("anthropic", "claude-sonnet-4-5");
	TAU_CHECK(model != NULL);
	if (model != NULL) {
		TAU_CHECK_STR_EQ(model->provider, "anthropic");
		TAU_CHECK_STR_EQ(model->api, "anthropic-messages");
		TAU_CHECK_STR_EQ(model->base_url, "https://api.anthropic.com");
		TAU_CHECK(model->reasoning);
		TAU_CHECK(model->supports_tools);
		TAU_CHECK(model->supports_images);
		TAU_CHECK_INT_EQ(model->context_window, 200000);
	}
	model = tau_ai_catalog_find("openai", "gpt-5");
	TAU_CHECK(model != NULL);
	if (model != NULL) {
		TAU_CHECK_STR_EQ(model->api, "openai-responses");
		TAU_CHECK(model->reasoning);
	}
	model = tau_ai_catalog_find("openai", "gpt-4.1");
	TAU_CHECK(model != NULL);
	if (model != NULL) {
		TAU_CHECK_STR_EQ(model->api, "openai-completions");
		TAU_CHECK(!model->reasoning);
	}
	model = tau_ai_catalog_find("deepseek", "deepseek-flash");
	TAU_CHECK(model != NULL);
	if (model != NULL) {
		TAU_CHECK_STR_EQ(model->api, "openai-completions");
		TAU_CHECK_STR_EQ(model->base_url, "https://api.deepseek.com");
		TAU_CHECK(model->reasoning);
		TAU_CHECK(model->supports_tools);
		TAU_CHECK(model->supports_images);
		TAU_CHECK_INT_EQ(model->context_window, 1000000);
		TAU_CHECK_INT_EQ(model->max_tokens, 384000);
	}
	model = tau_ai_catalog_find("deepseek", "deepseek-v4-pro");
	TAU_CHECK(model != NULL);
	if (model != NULL) {
		TAU_CHECK_STR_EQ(model->api, "openai-completions");
		TAU_CHECK_STR_EQ(model->base_url, "https://api.deepseek.com");
		TAU_CHECK(model->reasoning);
		TAU_CHECK(model->supports_tools);
		TAU_CHECK(!model->supports_images);
	}
	TAU_CHECK(tau_ai_catalog_find("anthropic", "missing") == NULL);
	TAU_CHECK(tau_ai_catalog_find("missing", "claude-sonnet-4-5") == NULL);
	TAU_CHECK(tau_ai_catalog_find(NULL, "x") == NULL);
	TAU_CHECK(tau_ai_catalog_find("x", NULL) == NULL);
}

int main(void) {
	test_parse();
	test_parse_invalid();
	test_thinking();
	test_catalog();
	TAU_TEST_REPORT("test_model");
}
