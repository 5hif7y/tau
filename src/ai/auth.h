#ifndef TAU_AI_AUTH_H
#define TAU_AI_AUTH_H

#include "core/err.h"
#include "core/str.h"

typedef struct {
	char *api_key;
	char *source;
} tau_ai_auth;

void tau_ai_auth_init(tau_ai_auth *auth);
void tau_ai_auth_free(tau_ai_auth *auth);
const char *tau_ai_auth_env_name(const char *provider);
int tau_ai_auth_resolve(tau_ai_auth *auth, const char *provider, const char *explicit_key,
						tau_err *err);
int tau_ai_auth_resolve_with_file(tau_ai_auth *auth, const char *provider,
								  const char *explicit_key, const char *auth_path,
								  tau_err *err);
int tau_ai_auth_resolve_default(tau_ai_auth *auth, const char *provider,
								const char *explicit_key, tau_err *err);
int tau_ai_auth_default_path(tau_str *out, tau_err *err);
int tau_ai_auth_read_file(const char *path, const char *provider, tau_ai_auth *auth,
						  tau_err *err);
int tau_ai_auth_store_key(const char *path, const char *provider, const char *key,
						  tau_err *err);

#endif
