#ifndef TAU_AI_FAUX_H
#define TAU_AI_FAUX_H

#include <stddef.h>

#include "ai/types.h"
#include "core/err.h"

typedef struct {
	char *text;
	char *error;
	char *tool_id;
	char *tool_name;
	char *tool_arguments;
	size_t chunk_size;
} tau_ai_faux;

void tau_ai_faux_init(tau_ai_faux *faux);
void tau_ai_faux_free(tau_ai_faux *faux);
int tau_ai_faux_set_text(tau_ai_faux *faux, const char *text, size_t len, tau_err *err);
int tau_ai_faux_set_error(tau_ai_faux *faux, const char *message, tau_err *err);
int tau_ai_faux_set_tool_call(tau_ai_faux *faux, const char *id, const char *name,
							  const char *arguments_json, tau_err *err);
int tau_ai_faux_stream(tau_ai_faux *faux, const tau_ai_request *request, tau_ai_event_cb cb,
					   void *ctx, tau_err *err);

#endif
