#include "coding/models_config.h"

#include <stdlib.h>
#include <string.h>

#include "ai/model.h"
#include "core/buf.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "yyjson.h"

#define DEFAULT_CONTEXT_WINDOW 128000u
#define DEFAULT_MAX_TOKENS 16384u
#define DEFAULT_IMAGE_WIDTH 2000u
#define DEFAULT_IMAGE_HEIGHT 2000u
#define DEFAULT_IMAGE_BYTES ((size_t)4718592)
#define DEFAULT_IMAGE_JPEG_QUALITY 80u

static yyjson_doc *read_json(const char *data, size_t len) {
	union {
		const char *readonly;
		char *writable;
	} cast;

	cast.readonly = data;
	return yyjson_read_opts(cast.writable, len, YYJSON_READ_NOFLAG, NULL, NULL);
}

static const char *json_str(yyjson_val *obj, const char *key) {
	yyjson_val *value = obj != NULL && yyjson_is_obj(obj) ? yyjson_obj_get(obj, key) : NULL;

	return value != NULL && yyjson_is_str(value) ? yyjson_get_str(value) : NULL;
}

static bool json_bool(yyjson_val *obj, const char *key, bool *out) {
	yyjson_val *value = obj != NULL && yyjson_is_obj(obj) ? yyjson_obj_get(obj, key) : NULL;

	if (value == NULL) {
		return false;
	}
	if (!yyjson_is_bool(value)) {
		return false;
	}
	*out = yyjson_get_bool(value);
	return true;
}

static bool json_uint(yyjson_val *obj, const char *key, uint32_t *out) {
	yyjson_val *value = obj != NULL && yyjson_is_obj(obj) ? yyjson_obj_get(obj, key) : NULL;

	if (value == NULL || !yyjson_is_int(value) || yyjson_get_sint(value) <= 0) {
		return false;
	}
	*out = (uint32_t)yyjson_get_sint(value);
	return true;
}

static bool api_supported(const char *api) {
	return api != NULL &&
		   (strcmp(api, "openai-completions") == 0 ||
			strcmp(api, "openai-responses") == 0 ||
			strcmp(api, "anthropic-messages") == 0);
}

static bool provider_is_builtin(const char *provider) {
	return strcmp(provider, "anthropic") == 0 || strcmp(provider, "openai") == 0 ||
		   strcmp(provider, "deepseek") == 0 || strcmp(provider, "faux") == 0;
}

/* pi accepts a literal, "$ENV" or "!command". Command expansion is not
 * implemented: a "!" value is a configuration error instead of a silent
 * empty key. */
static char *resolve_api_key(const char *value, tau_err *err) {
	const char *env;
	char *copy;

	if (value == NULL || value[0] == '\0') {
		return NULL;
	}
	if (value[0] == '!') {
		tau_err_set(err, TAU_ERR_INVALID, "models-json",
					"!command API keys are not supported");
		return NULL;
	}
	if (value[0] != '$') {
		copy = (char *)malloc(strlen(value) + 1);
		if (copy == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "models-json", "out of memory");
			return NULL;
		}
		memcpy(copy, value, strlen(value) + 1);
		return copy;
	}
	env = getenv(value + 1);
	if (env == NULL || env[0] == '\0') {
		return NULL;
	}
	copy = (char *)malloc(strlen(env) + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "models-json", "out of memory");
		return NULL;
	}
	memcpy(copy, env, strlen(env) + 1);
	return copy;
}

static bool model_supports_image(yyjson_val *model) {
	yyjson_val *input = yyjson_obj_get(model, "input");
	size_t i;
	size_t count;

	if (input == NULL || !yyjson_is_arr(input)) {
		return false;
	}
	count = yyjson_arr_size(input);
	for (i = 0; i < count; i++) {
		const char *value = yyjson_get_str(yyjson_arr_get(input, i));

		if (value != NULL && strcmp(value, "image") == 0) {
			return true;
		}
	}
	return false;
}

static int add_provider_models(const char *path, const char *provider_id, yyjson_val *config,
							   tau_err *err) {
	const char *provider_base = json_str(config, "baseUrl");
	const char *provider_api = json_str(config, "api");
	yyjson_val *models = yyjson_obj_get(config, "models");
	char *api_key = NULL;
	bool auth_header = false;
	size_t i;
	size_t count;
	int rc = TAU_OK;

	if (json_bool(config, "authHeader", &auth_header) && auth_header) {
		const char *configured = json_str(config, "apiKey");

		api_key = resolve_api_key(configured, err);
		if (api_key == NULL && err != NULL && err->code != TAU_OK) {
			return err->code;
		}
		if (api_key == NULL || api_key[0] == '\0') {
			free(api_key);
			tau_err_set(err, TAU_ERR_INVALID, "models-json",
						"%s: authHeader requires a resolved apiKey", path);
			return TAU_ERR_INVALID;
		}
	} else {
		/* Keyless local endpoints: no Authorization/x-api-key header. */
		api_key = (char *)calloc(1, 1);
		if (api_key == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "models-json", "out of memory");
			return TAU_ERR_NOMEM;
		}
	}

	if (models == NULL || !yyjson_is_arr(models)) {
		/* Built-in providers may only override provider fields; that part is
		 * not implemented yet, so an empty entry is a no-op. */
		if (!provider_is_builtin(provider_id)) {
			free(api_key);
			tau_err_set(err, TAU_ERR_INVALID, "models-json",
						"%s: provider '%s' needs a models array", path, provider_id);
			return TAU_ERR_INVALID;
		}
		free(api_key);
		return TAU_OK;
	}
	count = yyjson_arr_size(models);
	if (count == 0 && !provider_is_builtin(provider_id)) {
		free(api_key);
		tau_err_set(err, TAU_ERR_INVALID, "models-json",
					"%s: provider '%s' has no models", path, provider_id);
		return TAU_ERR_INVALID;
	}
	for (i = 0; i < count; i++) {
		yyjson_val *entry = yyjson_arr_get(models, i);
		const char *id = json_str(entry, "id");
		const char *name = json_str(entry, "name");
		const char *api = json_str(entry, "api");
		const char *base_url = json_str(entry, "baseUrl");
		tau_ai_model model;
		uint32_t number;

		if (entry == NULL || !yyjson_is_obj(entry)) {
			tau_err_set(err, TAU_ERR_INVALID, "models-json",
						"%s: model entry must be an object", path);
			rc = TAU_ERR_INVALID;
			break;
		}
		if (id == NULL || id[0] == '\0') {
			tau_err_set(err, TAU_ERR_INVALID, "models-json", "%s: model needs an id", path);
			rc = TAU_ERR_INVALID;
			break;
		}
		if (api == NULL) {
			api = provider_api;
		}
		if (base_url == NULL) {
			base_url = provider_base;
		}
		if (!api_supported(api)) {
			tau_err_set(err, TAU_ERR_INVALID, "models-json",
						"%s: %s/%s has unsupported api '%s'", path, provider_id, id,
						api != NULL ? api : "(none)");
			rc = TAU_ERR_INVALID;
			break;
		}
		if (base_url == NULL || base_url[0] == '\0') {
			tau_err_set(err, TAU_ERR_INVALID, "models-json",
						"%s: %s/%s needs a baseUrl", path, provider_id, id);
			rc = TAU_ERR_INVALID;
			break;
		}
		memset(&model, 0, sizeof(model));
		model.provider = provider_id;
		model.id = id;
		model.name = name != NULL ? name : id;
		model.api = api;
		model.base_url = base_url;
		model.api_key = api_key;
		model.context_window = DEFAULT_CONTEXT_WINDOW;
		model.max_tokens = DEFAULT_MAX_TOKENS;
		if (json_uint(entry, "contextWindow", &number)) {
			model.context_window = number;
		}
		if (json_uint(entry, "maxTokens", &number)) {
			model.max_tokens = number;
		}
		if (!json_bool(entry, "reasoning", &model.reasoning)) {
			model.reasoning = false;
		}
		model.supports_tools = true;
		if (json_bool(entry, "supportsTools", &model.supports_tools)) {
			/* explicit value wins */
		}
		model.supports_images = model_supports_image(entry);
		model.image_max_width = DEFAULT_IMAGE_WIDTH;
		model.image_max_height = DEFAULT_IMAGE_HEIGHT;
		model.image_max_bytes = DEFAULT_IMAGE_BYTES;
		model.image_jpeg_quality = DEFAULT_IMAGE_JPEG_QUALITY;
		rc = tau_ai_catalog_add_custom(&model, err);
		if (rc != TAU_OK) {
			break;
		}
	}
	free(api_key);
	return rc;
}

static int apply_document(const char *path, yyjson_doc *doc, tau_err *err) {
	yyjson_val *root = yyjson_doc_get_root(doc);
	yyjson_val *providers;
	yyjson_obj_iter iter;
	yyjson_val *key;

	if (root == NULL || !yyjson_is_obj(root)) {
		tau_err_set(err, TAU_ERR_JSON, "models-json", "%s: root must be an object", path);
		return TAU_ERR_JSON;
	}
	providers = yyjson_obj_get(root, "providers");
	if (providers == NULL) {
		return TAU_OK;
	}
	if (!yyjson_is_obj(providers)) {
		tau_err_set(err, TAU_ERR_JSON, "models-json", "%s: providers must be an object",
					path);
		return TAU_ERR_JSON;
	}
	if (!yyjson_obj_iter_init(providers, &iter)) {
		tau_err_set(err, TAU_ERR_JSON, "models-json", "%s: providers must be an object",
					path);
		return TAU_ERR_JSON;
	}
	while ((key = yyjson_obj_iter_next(&iter)) != NULL) {
		const char *provider_id = yyjson_get_str(key);
		yyjson_val *config = yyjson_obj_iter_get_val(key);
		int rc;

		if (provider_id == NULL || provider_id[0] == '\0' || !yyjson_is_obj(config)) {
			tau_err_set(err, TAU_ERR_JSON, "models-json", "%s: invalid provider entry",
						path);
			return TAU_ERR_JSON;
		}
		rc = add_provider_models(path, provider_id, config, err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	return TAU_OK;
}

static int load_file(const char *path, tau_err *err) {
	tau_buf buf;
	yyjson_doc *doc;
	size_t offset = 0;
	int rc;

	if (!tau_fs_exists(path)) {
		return TAU_OK;
	}
	tau_buf_init(&buf);
	rc = tau_fs_read_file(path, &buf, err);
	if (rc != TAU_OK) {
		tau_buf_free(&buf);
		return rc;
	}
	if (buf.len >= 3 && buf.data[0] == 0xEF && buf.data[1] == 0xBB &&
		buf.data[2] == 0xBF) {
		offset = 3;
	}
	doc = read_json((const char *)buf.data + offset, buf.len - offset);
	tau_buf_free(&buf);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "models-json", "%s: invalid JSON", path);
		return TAU_ERR_JSON;
	}
	rc = apply_document(path, doc, err);
	yyjson_doc_free(doc);
	return rc;
}

int tau_models_config_load(const char *cwd, const char *agent_dir, bool project_trusted,
						   tau_err *err) {
	tau_str global_path;
	tau_str project_path;
	int rc;

	if (cwd == NULL || agent_dir == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "models-json", "null cwd or agent dir");
		return TAU_ERR_INVALID;
	}
	tau_ai_catalog_reset_custom();
	tau_str_init(&global_path);
	tau_str_init(&project_path);
	rc = tau_path_join(&global_path, agent_dir, "models.json", err);
	if (rc == TAU_OK) {
		rc = load_file(tau_str_cstr(&global_path), err);
	}
	if (rc == TAU_OK && project_trusted) {
		rc = tau_path_join(&project_path, cwd, ".pi/models.json", err);
	}
	if (rc == TAU_OK && project_trusted) {
		rc = load_file(tau_str_cstr(&project_path), err);
	}
	tau_str_free(&project_path);
	tau_str_free(&global_path);
	if (rc != TAU_OK) {
		tau_ai_catalog_reset_custom();
	}
	return rc;
}

void tau_models_config_reset(void) {
	tau_ai_catalog_reset_custom();
}
