#include "ai/auth.h"

#include <stdlib.h>
#include <string.h>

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
