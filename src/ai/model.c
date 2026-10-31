#include "ai/model.h"

#include <stdio.h>
#include <string.h>

#define IMAGE_MAX_WIDTH 2000u
#define IMAGE_MAX_HEIGHT 2000u
#define IMAGE_MAX_BYTES ((size_t)4718592)
#define IMAGE_JPEG_QUALITY 80u

static const tau_ai_model catalog[] = {
	{
		"anthropic",
		"claude-sonnet-4-5",
		"Claude Sonnet 4.5",
		"anthropic-messages",
		"https://api.anthropic.com",
		200000,
		64000,
		true,
		true,
		true,
		IMAGE_MAX_WIDTH,
		IMAGE_MAX_HEIGHT,
		IMAGE_MAX_BYTES,
		IMAGE_JPEG_QUALITY,
	},
	{
		"anthropic",
		"claude-haiku-4-5",
		"Claude Haiku 4.5",
		"anthropic-messages",
		"https://api.anthropic.com",
		200000,
		64000,
		true,
		true,
		true,
		IMAGE_MAX_WIDTH,
		IMAGE_MAX_HEIGHT,
		IMAGE_MAX_BYTES,
		IMAGE_JPEG_QUALITY,
	},
	{
		"openai",
		"gpt-4.1",
		"GPT-4.1",
		"openai-completions",
		"https://api.openai.com/v1",
		1047576,
		32768,
		false,
		true,
		true,
		IMAGE_MAX_WIDTH,
		IMAGE_MAX_HEIGHT,
		IMAGE_MAX_BYTES,
		IMAGE_JPEG_QUALITY,
	},
	{
		"openai",
		"gpt-5",
		"GPT-5",
		"openai-completions",
		"https://api.openai.com/v1",
		400000,
		128000,
		true,
		true,
		true,
		IMAGE_MAX_WIDTH,
		IMAGE_MAX_HEIGHT,
		IMAGE_MAX_BYTES,
		IMAGE_JPEG_QUALITY,
	},
	{
		"deepseek",
		"deepseek-flash",
		"DeepSeek V4.1 Flash",
		"openai-completions",
		"https://api.deepseek.com",
		1000000,
		384000,
		true,
		true,
		true,
		IMAGE_MAX_WIDTH,
		IMAGE_MAX_HEIGHT,
		IMAGE_MAX_BYTES,
		IMAGE_JPEG_QUALITY,
	},
	{
		"deepseek",
		"deepseek-v4-pro",
		"DeepSeek V4 Pro",
		"openai-completions",
		"https://api.deepseek.com",
		1000000,
		384000,
		true,
		true,
		false,
		IMAGE_MAX_WIDTH,
		IMAGE_MAX_HEIGHT,
		IMAGE_MAX_BYTES,
		IMAGE_JPEG_QUALITY,
	},
};

static const char *const thinking_levels[] = {
	"off",
	"minimal",
	"low",
	"medium",
	"high",
	"xhigh",
	"max",
};

static int copy_part(char *out, size_t cap, const char *data, size_t len, tau_err *err) {
	if (len >= cap) {
		tau_err_set(err, TAU_ERR_PARSE, "ai-model", "model identifier component is too long");
		return TAU_ERR_PARSE;
	}
	memcpy(out, data, len);
	out[len] = '\0';
	return TAU_OK;
}

bool tau_ai_thinking_level_valid(const char *level) {
	size_t i;

	if (level == NULL) {
		return false;
	}
	for (i = 0; i < tau_ai_thinking_level_count(); i++) {
		if (strcmp(level, tau_ai_thinking_level_at(i)) == 0) {
			return true;
		}
	}
	return false;
}

size_t tau_ai_thinking_level_count(void) {
	return sizeof(thinking_levels) / sizeof(thinking_levels[0]);
}

const char *tau_ai_thinking_level_at(size_t index) {
	if (index >= tau_ai_thinking_level_count()) {
		return NULL;
	}
	return thinking_levels[index];
}

int tau_ai_model_parse(const char *text, tau_ai_model_spec *spec, tau_err *err) {
	const char *slash;
	const char *colon;
	size_t provider_len;
	size_t id_len;

	if (text == NULL || spec == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-model", "null model specification");
		return TAU_ERR_INVALID;
	}
	memset(spec, 0, sizeof(*spec));
	slash = strchr(text, '/');
	if (slash == NULL || slash == text || slash[1] == '\0') {
		tau_err_set(err, TAU_ERR_PARSE, "ai-model", "expected provider/model");
		return TAU_ERR_PARSE;
	}
	provider_len = (size_t)(slash - text);
	id_len = strlen(slash + 1);
	if (copy_part(spec->provider, sizeof(spec->provider), text, provider_len, err) != TAU_OK) {
		return TAU_ERR_PARSE;
	}

	colon = strrchr(slash + 1, ':');
	if (colon == slash + 1) {
		tau_err_set(err, TAU_ERR_PARSE, "ai-model", "empty model id");
		return TAU_ERR_PARSE;
	}
	if (colon != NULL) {
		if (tau_ai_thinking_level_valid(colon + 1)) {
			if (copy_part(spec->thinking, sizeof(spec->thinking), colon + 1,
						  strlen(colon + 1), err) != TAU_OK) {
				return TAU_ERR_PARSE;
			}
			spec->has_thinking = true;
			id_len = (size_t)(colon - (slash + 1));
		} else if (colon[1] == '\0') {
			tau_err_set(err, TAU_ERR_PARSE, "ai-model", "empty thinking suffix");
			return TAU_ERR_PARSE;
		}
	}
	if (id_len == 0) {
		tau_err_set(err, TAU_ERR_PARSE, "ai-model", "empty model id");
		return TAU_ERR_PARSE;
	}
	if (copy_part(spec->id, sizeof(spec->id), slash + 1, id_len, err) != TAU_OK) {
		return TAU_ERR_PARSE;
	}
	return TAU_OK;
}

size_t tau_ai_catalog_count(void) {
	return sizeof(catalog) / sizeof(catalog[0]);
}

const tau_ai_model *tau_ai_catalog_at(size_t index) {
	if (index >= tau_ai_catalog_count()) {
		return NULL;
	}
	return &catalog[index];
}

const tau_ai_model *tau_ai_catalog_find(const char *provider, const char *id) {
	size_t i;

	if (provider == NULL || id == NULL) {
		return NULL;
	}
	for (i = 0; i < tau_ai_catalog_count(); i++) {
		if (strcmp(catalog[i].provider, provider) == 0 && strcmp(catalog[i].id, id) == 0) {
			return &catalog[i];
		}
	}
	return NULL;
}

const tau_ai_model *tau_ai_catalog_default(void) {
	return &catalog[0];
}
