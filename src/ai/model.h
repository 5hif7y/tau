#ifndef TAU_AI_MODEL_H
#define TAU_AI_MODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

typedef struct {
	const char *provider;
	const char *id;
	const char *name;
	const char *api;
	const char *base_url;
	uint32_t context_window;
	uint32_t max_tokens;
	bool reasoning;
	bool supports_tools;
	bool supports_images;
	uint32_t image_max_width;
	uint32_t image_max_height;
	size_t image_max_bytes;
	unsigned image_jpeg_quality;
	/*
	 * Custom models loaded from models.json: NULL for built-in entries, an
	 * empty string for keyless endpoints (omit the auth header), or the
	 * resolved literal/env key. Built-in providers keep using --api-key,
	 * auth.json and the provider environment variable.
	 */
	const char *api_key;
} tau_ai_model;

typedef struct {
	char provider[64];
	char id[128];
	char thinking[16];
	bool has_thinking;
} tau_ai_model_spec;

int tau_ai_model_parse(const char *text, tau_ai_model_spec *spec, tau_err *err);
bool tau_ai_thinking_level_valid(const char *level);
size_t tau_ai_thinking_level_count(void);
const char *tau_ai_thinking_level_at(size_t index);

size_t tau_ai_catalog_count(void);
const tau_ai_model *tau_ai_catalog_at(size_t index);
const tau_ai_model *tau_ai_catalog_find(const char *provider, const char *id);
const tau_ai_model *tau_ai_catalog_default(void);

/*
 * Fuzzy matching for `tau models list [query]` and the RPC
 * `get_available_models` query. A NULL/empty query matches everything.
 * `tau_ai_model_match_score` ranks id/name/provider matches; a higher score is
 * a better match and 0 means no match. `tau_ai_catalog_search` writes at most
 * `cap` pointers sorted by score and returns how many matched.
 */
int tau_ai_model_match_text(const char *query, const char *text);
int tau_ai_model_match_score(const char *query, const tau_ai_model *model);
size_t tau_ai_catalog_search(const char *query, const tau_ai_model **out, size_t cap);

/*
 * User models loaded from models.json. `add` deep-copies the entry and
 * replaces a previous custom entry with the same provider/id (project settings
 * load after global ones). Custom entries shadow built-in ones in `find`.
 * `reset` frees them; both are single-threaded startup helpers.
 */
int tau_ai_catalog_add_custom(const tau_ai_model *model, tau_err *err);
void tau_ai_catalog_reset_custom(void);

#endif
