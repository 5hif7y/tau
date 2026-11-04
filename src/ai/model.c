#include "ai/model.h"

#include <stdio.h>
#include <stdlib.h>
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
		NULL,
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
		NULL,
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
		NULL,
	},
	{
		"openai",
		"gpt-5",
		"GPT-5",
		"openai-responses",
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
		NULL,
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
		NULL,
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
		NULL,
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

typedef struct {
	tau_ai_model model;
	char *provider;
	char *id;
	char *name;
	char *api;
	char *base_url;
	char *api_key;
} custom_model_entry;

static custom_model_entry *custom_models;
static size_t custom_model_count;
static size_t custom_model_cap;

#define STATIC_MODEL_COUNT (sizeof(catalog) / sizeof(catalog[0]))

static void custom_model_clear(custom_model_entry *entry) {
	free(entry->provider);
	free(entry->id);
	free(entry->name);
	free(entry->api);
	free(entry->base_url);
	free(entry->api_key);
	memset(entry, 0, sizeof(*entry));
}

static char *dup_catalog_str(const char *text, const char *field, tau_err *err) {
	char *copy;
	size_t len;

	if (text == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-model", "custom model is missing %s", field);
		return NULL;
	}
	len = strlen(text);
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "ai-model", "out of memory copying model %s", field);
		return NULL;
	}
	memcpy(copy, text, len + 1);
	return copy;
}

int tau_ai_catalog_add_custom(const tau_ai_model *model, tau_err *err) {
	custom_model_entry entry;
	size_t i;

	if (model == NULL || model->provider == NULL || model->id == NULL ||
		model->api == NULL || model->base_url == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-model",
					"custom model needs provider, id, api and base_url");
		return TAU_ERR_INVALID;
	}
	memset(&entry, 0, sizeof(entry));
	entry.provider = dup_catalog_str(model->provider, "provider", err);
	entry.id = dup_catalog_str(model->id, "id", err);
	entry.name = dup_catalog_str(model->name != NULL ? model->name : model->id, "name", err);
	entry.api = dup_catalog_str(model->api, "api", err);
	entry.base_url = dup_catalog_str(model->base_url, "base_url", err);
	entry.api_key = dup_catalog_str(model->api_key != NULL ? model->api_key : "",
									"api_key", err);
	if (entry.provider == NULL || entry.id == NULL || entry.name == NULL ||
		entry.api == NULL || entry.base_url == NULL || entry.api_key == NULL) {
		custom_model_clear(&entry);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	entry.model.provider = entry.provider;
	entry.model.id = entry.id;
	entry.model.name = entry.name;
	entry.model.api = entry.api;
	entry.model.base_url = entry.base_url;
	entry.model.api_key = entry.api_key;
	entry.model.context_window = model->context_window;
	entry.model.max_tokens = model->max_tokens;
	entry.model.reasoning = model->reasoning;
	entry.model.supports_tools = model->supports_tools;
	entry.model.supports_images = model->supports_images;
	entry.model.image_max_width = model->image_max_width;
	entry.model.image_max_height = model->image_max_height;
	entry.model.image_max_bytes = model->image_max_bytes;
	entry.model.image_jpeg_quality = model->image_jpeg_quality;

	for (i = 0; i < custom_model_count; i++) {
		if (strcmp(custom_models[i].model.provider, entry.model.provider) == 0 &&
			strcmp(custom_models[i].model.id, entry.model.id) == 0) {
			custom_model_clear(&custom_models[i]);
			custom_models[i] = entry;
			return TAU_OK;
		}
	}
	if (custom_model_count == custom_model_cap) {
		size_t next_cap = custom_model_cap == 0 ? 8 : custom_model_cap * 2;
		custom_model_entry *next =
			(custom_model_entry *)realloc(custom_models, next_cap * sizeof(*next));

		if (next == NULL) {
			custom_model_clear(&entry);
			tau_err_set(err, TAU_ERR_NOMEM, "ai-model", "out of memory adding model");
			return TAU_ERR_NOMEM;
		}
		custom_models = next;
		custom_model_cap = next_cap;
	}
	custom_models[custom_model_count++] = entry;
	return TAU_OK;
}

void tau_ai_catalog_reset_custom(void) {
	size_t i;

	for (i = 0; i < custom_model_count; i++) {
		custom_model_clear(&custom_models[i]);
	}
	free(custom_models);
	custom_models = NULL;
	custom_model_count = 0;
	custom_model_cap = 0;
}

size_t tau_ai_catalog_count(void) {
	return STATIC_MODEL_COUNT + custom_model_count;
}

const tau_ai_model *tau_ai_catalog_at(size_t index) {
	if (index < STATIC_MODEL_COUNT) {
		return &catalog[index];
	}
	index -= STATIC_MODEL_COUNT;
	if (index >= custom_model_count) {
		return NULL;
	}
	return &custom_models[index].model;
}

const tau_ai_model *tau_ai_catalog_find(const char *provider, const char *id) {
	size_t i;

	if (provider == NULL || id == NULL) {
		return NULL;
	}
	/* Custom entries shadow built-in ones; later entries win. */
	for (i = custom_model_count; i > 0; i--) {
		const tau_ai_model *model = &custom_models[i - 1].model;

		if (strcmp(model->provider, provider) == 0 && strcmp(model->id, id) == 0) {
			return model;
		}
	}
	for (i = 0; i < STATIC_MODEL_COUNT; i++) {
		if (strcmp(catalog[i].provider, provider) == 0 && strcmp(catalog[i].id, id) == 0) {
			return &catalog[i];
		}
	}
	return NULL;
}

const tau_ai_model *tau_ai_catalog_default(void) {
	return &catalog[0];
}

static bool static_model_shadowed(size_t index) {
	size_t i;

	for (i = 0; i < custom_model_count; i++) {
		if (strcmp(custom_models[i].model.provider, catalog[index].provider) == 0 &&
			strcmp(custom_models[i].model.id, catalog[index].id) == 0) {
			return true;
		}
	}
	return false;
}

static int ascii_lower(int c) {
	return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

static bool equal_ci(const char *a, const char *b) {
	size_t i;

	if (a == NULL || b == NULL) {
		return false;
	}
	for (i = 0; a[i] != '\0' && b[i] != '\0'; i++) {
		if (ascii_lower((unsigned char)a[i]) != ascii_lower((unsigned char)b[i])) {
			return false;
		}
	}
	return a[i] == '\0' && b[i] == '\0';
}

static bool starts_with_ci(const char *text, const char *prefix) {
	size_t i;

	if (text == NULL || prefix == NULL) {
		return false;
	}
	for (i = 0; prefix[i] != '\0'; i++) {
		if (text[i] == '\0' ||
			ascii_lower((unsigned char)text[i]) != ascii_lower((unsigned char)prefix[i])) {
			return false;
		}
	}
	return true;
}

static bool contains_ci(const char *text, const char *needle) {
	size_t i;

	if (text == NULL || needle == NULL || needle[0] == '\0') {
		return needle != NULL && needle[0] == '\0';
	}
	for (i = 0; text[i] != '\0'; i++) {
		if (starts_with_ci(text + i, needle)) {
			return true;
		}
	}
	return false;
}

/* Subsequence match: every query character must appear in order. Rewards
 * consecutive runs and matches at a word boundary so "gpt5" finds "gpt-5". */
static int fuzzy_text(const char *query, const char *text) {
	const char *cursor = text;
	int score = 1000;
	int run = 0;
	size_t i;

	if (query == NULL || text == NULL) {
		return 0;
	}
	for (i = 0; query[i] != '\0'; i++) {
		bool found = false;

		while (*cursor != '\0') {
			if (ascii_lower((unsigned char)*cursor) ==
				ascii_lower((unsigned char)query[i])) {
				found = true;
				score += 1 + (run > 0 ? 2 : 0);
				if (cursor == text || cursor[-1] == '/' || cursor[-1] == '-' ||
					cursor[-1] == '_' || cursor[-1] == '.' || cursor[-1] == ' ') {
					score += 3;
				}
				cursor++;
				run++;
				break;
			}
			run = 0;
			cursor++;
		}
		if (!found) {
			return 0;
		}
	}
	return score;
}

int tau_ai_model_match_text(const char *query, const char *text) {
	size_t text_len;
	size_t query_len;
	int score;

	if (query == NULL || query[0] == '\0') {
		return 1;
	}
	if (text == NULL) {
		return 0;
	}
	text_len = strlen(text);
	query_len = strlen(query);
	if (equal_ci(text, query)) {
		return 8000;
	}
	if (starts_with_ci(text, query)) {
		return 7000 + (int)(text_len > query_len ? 0 : 100);
	}
	if (contains_ci(text, query)) {
		score = 6000 - (int)(text_len > 64 ? 64 : text_len);
		return score > 5000 ? score : 5000;
	}
	return fuzzy_text(query, text);
}

int tau_ai_model_match_score(const char *query, const tau_ai_model *model) {
	char combined[192];
	int id_score;
	int name_score;
	int provider_score;
	int combined_score;

	if (query == NULL || query[0] == '\0') {
		return 1;
	}
	if (model == NULL) {
		return 0;
	}
	id_score = tau_ai_model_match_text(query, model->id);
	name_score = tau_ai_model_match_text(query, model->name);
	provider_score = tau_ai_model_match_text(query, model->provider);
	(void)snprintf(combined, sizeof(combined), "%s/%s %s", model->provider, model->id,
				   model->name != NULL ? model->name : "");
	combined_score = tau_ai_model_match_text(query, combined);
	/* An id match beats the same match in the display name or provider. */
	if (id_score > 0) {
		id_score += 500;
	}
	if (name_score > 0) {
		name_score += 200;
	}
	if (id_score >= name_score && id_score >= provider_score && id_score >= combined_score) {
		return id_score;
	}
	if (name_score >= provider_score && name_score >= combined_score) {
		return name_score;
	}
	return provider_score >= combined_score ? provider_score : combined_score;
}

size_t tau_ai_catalog_search(const char *query, const tau_ai_model **out, size_t cap) {
	const tau_ai_model **models;
	bool *used;
	size_t total = tau_ai_catalog_count();
	size_t count = 0;
	size_t written = 0;
	size_t i;

	if (out == NULL || cap == 0) {
		return 0;
	}
	models = (const tau_ai_model **)malloc(total * sizeof(*models));
	if (models == NULL) {
		return 0;
	}
	for (i = 0; i < STATIC_MODEL_COUNT; i++) {
		if (!static_model_shadowed(i)) {
			models[count++] = &catalog[i];
		}
	}
	for (i = 0; i < custom_model_count; i++) {
		models[count++] = &custom_models[i].model;
	}
	if (query == NULL || query[0] == '\0') {
		for (i = 0; i < count && written < cap; i++) {
			out[written++] = models[i];
		}
		free(models);
		return written;
	}
	used = (bool *)calloc(count, sizeof(*used));
	if (used == NULL) {
		free(models);
		return 0;
	}
	while (written < cap) {
		size_t best = count;
		int best_score = 0;

		for (i = 0; i < count; i++) {
			int score;

			if (used[i]) {
				continue;
			}
			score = tau_ai_model_match_score(query, models[i]);
			if (score > best_score) {
				best_score = score;
				best = i;
			}
		}
		if (best == count) {
			break;
		}
		used[best] = true;
		out[written++] = models[best];
	}
	free(used);
	free(models);
	return written;
}
