#ifndef TAU_AI_PROVIDER_H
#define TAU_AI_PROVIDER_H

#include "ai/faux.h"
#include "ai/types.h"
#include "core/err.h"

/*
 * A provider stream function owns the transport for one request. `state` is
 * reserved for providers that need per-instance configuration (the faux
 * provider) and is NULL for the wire providers.
 */
typedef struct tau_ai_provider {
	const char *api;
	void *state;
	int (*stream)(void *state, const tau_ai_request *request, const char *base_url,
				  tau_ai_event_cb on_event, void *ctx, tau_err *err);
} tau_ai_provider;

const tau_ai_provider *tau_ai_provider_find(const char *api);
tau_ai_provider tau_ai_provider_faux(tau_ai_faux *faux);
int tau_ai_provider_stream(const tau_ai_provider *provider, const tau_ai_request *request,
						   const char *base_url, tau_ai_event_cb on_event, void *ctx,
						   tau_err *err);

#endif
