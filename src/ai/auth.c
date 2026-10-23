#include "ai/auth.h"

#include <stdlib.h>
#include <string.h>

#include "core/buf.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "yyjson.h"

static const struct {
	const char *provider;
	const char *env;
} provider_env[] = {
	{"anthropic", "ANTHROPIC_API_KEY"},
	{"openai", "OPENAI_API_KEY"},
	{"openrouter", "OPENROUTER_API_KEY"},
	{"google", "GOOGLE_API_KEY"},
	{"groq", "GROQ_API_KEY"},
	{"mistral", "MISTRAL_API_KEY"},
	{"deepseek", "DEEPSEEK_API_KEY"},
	{"xai", "XAI_API_KEY"},
};

static char *dup_cstr(const char *text, tau_err *err) {
	char *copy;
	size_t len;

	if (text == NULL) {
		return NULL;
	}
	len = strlen(text);
	if (len == (size_t)-1) {
		tau_err_set(err, TAU_ERR_NOMEM, "ai-auth", "string is too large");
		return NULL;
	}
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "ai-auth", "out of memory copying key");
		return NULL;
	}
	memcpy(copy, text, len + 1);
	return copy;
}

static void auth_clear(tau_ai_auth *auth) {
	if (auth == NULL) {
		return;
	}
	free(auth->api_key);
	free(auth->source);
	auth->api_key = NULL;
	auth->source = NULL;
}

static int auth_set(tau_ai_auth *auth, const char *key, const char *source, tau_err *err) {
	char *key_copy;
	char *source_copy;

	key_copy = dup_cstr(key, err);
	if (key_copy == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	source_copy = dup_cstr(source, err);
	if (source_copy == NULL) {
		free(key_copy);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	auth_clear(auth);
	auth->api_key = key_copy;
	auth->source = source_copy;
	return TAU_OK;
}

void tau_ai_auth_init(tau_ai_auth *auth) {
	if (auth == NULL) {
		return;
	}
	memset(auth, 0, sizeof(*auth));
}

void tau_ai_auth_free(tau_ai_auth *auth) {
	auth_clear(auth);
}

static yyjson_doc *read_json(const char *data, size_t len) {
	union {
		const char *readonly;
		char *writable;
	} cast;

	cast.readonly = data;
	return yyjson_read_opts(cast.writable, len, YYJSON_READ_NOFLAG, NULL, NULL);
}

static yyjson_val *obj_get(yyjson_val *obj, const char *key) {
	if (obj == NULL || !yyjson_is_obj(obj)) {
		return NULL;
	}
	return yyjson_obj_get(obj, key);
}

static const char *json_str(yyjson_val *obj, const char *key) {
	yyjson_val *value = obj_get(obj, key);

	if (value == NULL || !yyjson_is_str(value)) {
		return NULL;
	}
	return yyjson_get_str(value);
}

int tau_ai_auth_default_path(tau_str *out, tau_err *err) {
	tau_str home;
	tau_str agent;
	int rc;

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-auth", "null output path");
		return TAU_ERR_INVALID;
	}
	tau_str_init(&home);
	tau_str_init(&agent);
	rc = tau_path_home(&home, err);
	if (rc == TAU_OK) {
		rc = tau_path_join(&agent, tau_str_cstr(&home), ".pi/agent", err);
	}
	if (rc == TAU_OK) {
		rc = tau_path_join(out, tau_str_cstr(&agent), "auth.json", err);
	}
	tau_str_free(&agent);
	tau_str_free(&home);
	return rc;
}

int tau_ai_auth_read_file(const char *path, const char *provider, tau_ai_auth *auth,
						  tau_err *err) {
	tau_buf buf;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	yyjson_val *credential;
	const char *type;
	const char *key;
	int rc;

	if (path == NULL || provider == NULL || auth == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-auth", "null path, provider, or auth");
		return TAU_ERR_INVALID;
	}
	auth_clear(auth);
	if (!tau_fs_exists(path)) {
		return TAU_OK;
	}
	tau_buf_init(&buf);
	rc = tau_fs_read_file(path, &buf, err);
	if (rc != TAU_OK) {
		tau_buf_free(&buf);
		return rc;
	}
	if (buf.len == 0) {
		tau_buf_free(&buf);
		return TAU_OK;
	}
	doc = read_json((const char *)buf.data, buf.len);
	tau_buf_free(&buf);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "ai-auth", "invalid auth file JSON");
		return TAU_ERR_JSON;
	}
	root = yyjson_doc_get_root(doc);
	if (root == NULL || !yyjson_is_obj(root)) {
		yyjson_doc_free(doc);
		tau_err_set(err, TAU_ERR_JSON, "ai-auth", "auth file must be a JSON object");
		return TAU_ERR_JSON;
	}
	credential = obj_get(root, provider);
	if (credential == NULL) {
		yyjson_doc_free(doc);
		return TAU_OK;
	}
	if (!yyjson_is_obj(credential)) {
		yyjson_doc_free(doc);
		tau_err_set(err, TAU_ERR_JSON, "ai-auth", "invalid credential for provider '%s'",
					provider);
		return TAU_ERR_JSON;
	}
	type = json_str(credential, "type");
	key = json_str(credential, "key");
	if (type == NULL || strcmp(type, "api_key") != 0 || key == NULL || key[0] == '\0') {
		yyjson_doc_free(doc);
		return TAU_OK;
	}
	rc = auth_set(auth, key, path, err);
	yyjson_doc_free(doc);
	return rc;
}

int tau_ai_auth_resolve_with_file(tau_ai_auth *auth, const char *provider,
								  const char *explicit_key, const char *auth_path,
								  tau_err *err) {
	const char *env_name;
	const char *env_value;
	int rc;

	if (auth == NULL || provider == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-auth", "null auth or provider");
		return TAU_ERR_INVALID;
	}
	auth_clear(auth);
	if (explicit_key != NULL && explicit_key[0] != '\0') {
		return auth_set(auth, explicit_key, "explicit", err);
	}
	if (auth_path != NULL) {
		rc = tau_ai_auth_read_file(auth_path, provider, auth, err);
		if (rc != TAU_OK) {
			return rc;
		}
		if (auth->api_key != NULL) {
			return TAU_OK;
		}
	}
	env_name = tau_ai_auth_env_name(provider);
	if (env_name != NULL) {
		env_value = getenv(env_name);
		if (env_value != NULL && env_value[0] != '\0') {
			return auth_set(auth, env_value, env_name, err);
		}
	}
	tau_err_set(err, TAU_ERR_STATE, "ai-auth", "missing API key for provider '%s'", provider);
	return TAU_ERR_STATE;
}

int tau_ai_auth_resolve_default(tau_ai_auth *auth, const char *provider,
								const char *explicit_key, tau_err *err) {
	tau_str path;
	int rc;

	tau_str_init(&path);
	rc = tau_ai_auth_default_path(&path, err);
	if (rc != TAU_OK) {
		tau_str_free(&path);
		tau_err_clear(err);
		return tau_ai_auth_resolve(auth, provider, explicit_key, err);
	}
	rc = tau_ai_auth_resolve_with_file(auth, provider, explicit_key, tau_str_cstr(&path), err);
	tau_str_free(&path);
	return rc;
}

int tau_ai_auth_store_key(const char *path, const char *provider, const char *key,
						  tau_err *err) {
	tau_buf buf;
	tau_str dir;
	tau_str out;
	yyjson_doc *doc = NULL;
	yyjson_mut_doc *mutable_doc;
	yyjson_mut_val *root;
	yyjson_mut_val *credential;
	char *text;
	size_t text_len = 0;
	int rc = TAU_OK;

	if (path == NULL || provider == NULL || key == NULL || key[0] == '\0') {
		tau_err_set(err, TAU_ERR_INVALID, "ai-auth", "invalid auth file path or key");
		return TAU_ERR_INVALID;
	}
	tau_buf_init(&buf);
	tau_str_init(&dir);
	tau_str_init(&out);
	if (tau_fs_exists(path)) {
		rc = tau_fs_read_file(path, &buf, err);
		if (rc != TAU_OK) {
			goto cleanup;
		}
	}
	if (buf.len != 0) {
		doc = read_json((const char *)buf.data, buf.len);
		if (doc == NULL) {
			tau_err_set(err, TAU_ERR_JSON, "ai-auth", "invalid auth file JSON");
			rc = TAU_ERR_JSON;
			goto cleanup;
		}
	}
	if (doc != NULL) {
		yyjson_val *root_val = yyjson_doc_get_root(doc);
		if (root_val == NULL || !yyjson_is_obj(root_val)) {
			tau_err_set(err, TAU_ERR_JSON, "ai-auth", "auth file must be a JSON object");
			rc = TAU_ERR_JSON;
			goto cleanup;
		}
		mutable_doc = yyjson_doc_mut_copy(doc, NULL);
	} else {
		mutable_doc = yyjson_mut_doc_new(NULL);
	}
	if (mutable_doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "ai-auth", "out of memory building auth file");
		rc = TAU_ERR_NOMEM;
		goto cleanup;
	}
	if (doc != NULL) {
		root = yyjson_mut_doc_get_root(mutable_doc);
	} else {
		root = yyjson_mut_obj(mutable_doc);
		if (root != NULL) {
			yyjson_mut_doc_set_root(mutable_doc, root);
		}
	}
	credential = yyjson_mut_obj(mutable_doc);
	if (root == NULL || credential == NULL) {
		yyjson_mut_doc_free(mutable_doc);
		tau_err_set(err, TAU_ERR_NOMEM, "ai-auth", "out of memory building auth file");
		rc = TAU_ERR_NOMEM;
		goto cleanup;
	}
	yyjson_mut_obj_add_strcpy(mutable_doc, credential, "type", "api_key");
	yyjson_mut_obj_add_strcpy(mutable_doc, credential, "key", key);
	yyjson_mut_obj_put(root, yyjson_mut_strcpy(mutable_doc, provider), credential);
	text = yyjson_mut_write(mutable_doc, YYJSON_WRITE_PRETTY, &text_len);
	if (text == NULL) {
		yyjson_mut_doc_free(mutable_doc);
		tau_err_set(err, TAU_ERR_JSON, "ai-auth", "failed to serialize auth file");
		rc = TAU_ERR_JSON;
		goto cleanup;
	}
	rc = tau_str_set(&out, text, text_len, err);
	free(text);
	yyjson_mut_doc_free(mutable_doc);
	if (rc != TAU_OK) {
		goto cleanup;
	}
	rc = tau_str_append_cstr(&out, "\n", err);
	if (rc != TAU_OK) {
		goto cleanup;
	}
	rc = tau_path_dirname(path, &dir, err);
	if (rc != TAU_OK) {
		goto cleanup;
	}
	rc = tau_fs_mkdir_p_mode(tau_str_cstr(&dir), 0700u, err);
	if (rc != TAU_OK) {
		goto cleanup;
	}
	rc = tau_fs_write_file_mode(path, out.data, out.len, 0600u, err);

cleanup:
	if (doc != NULL) {
		yyjson_doc_free(doc);
	}
	tau_str_free(&out);
	tau_str_free(&dir);
	tau_buf_free(&buf);
	return rc;
}

const char *tau_ai_auth_env_name(const char *provider) {
	size_t i;

	if (provider == NULL) {
		return NULL;
	}
	for (i = 0; i < sizeof(provider_env) / sizeof(provider_env[0]); i++) {
		if (strcmp(provider, provider_env[i].provider) == 0) {
			return provider_env[i].env;
		}
	}
	return NULL;
}

int tau_ai_auth_resolve(tau_ai_auth *auth, const char *provider, const char *explicit_key,
						tau_err *err) {
	const char *env_name;
	const char *env_value;

	if (auth == NULL || provider == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "ai-auth", "null auth or provider");
		return TAU_ERR_INVALID;
	}
	auth_clear(auth);
	if (explicit_key != NULL && explicit_key[0] != '\0') {
		return auth_set(auth, explicit_key, "explicit", err);
	}
	env_name = tau_ai_auth_env_name(provider);
	if (env_name != NULL) {
		env_value = getenv(env_name);
		if (env_value != NULL && env_value[0] != '\0') {
			return auth_set(auth, env_value, env_name, err);
		}
	}
	tau_err_set(err, TAU_ERR_STATE, "ai-auth", "missing API key for provider '%s'", provider);
	return TAU_ERR_STATE;
}
