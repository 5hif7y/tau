#ifndef TAU_AI_AUTH_H
#define TAU_AI_AUTH_H

#include "core/err.h"

typedef struct {
	char *api_key;
	char *source;
} tau_ai_auth;

void tau_ai_auth_init(tau_ai_auth *auth);
void tau_ai_auth_free(tau_ai_auth *auth);
const char *tau_ai_auth_env_name(const char *provider);
int tau_ai_auth_resolve(tau_ai_auth *auth, const char *provider, const char *explicit_key,
						tau_err *err);

#endif
