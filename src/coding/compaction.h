#ifndef TAU_CODING_COMPACTION_H
#define TAU_CODING_COMPACTION_H

#include <stdbool.h>
#include <stddef.h>

#include "ai/provider.h"
#include "ai/types.h"
#include "coding/session.h"
#include "coding/settings.h"
#include "core/err.h"
#include "core/str.h"

#define TAU_COMPACTION_DEFAULT_CONTEXT_WINDOW 128000U

typedef struct {
	bool valid;
	char *first_kept_entry_id;
	char *previous_summary;
	tau_ai_message *messages;
	size_t message_count;
	size_t tokens_before;
} tau_compaction_plan;

void tau_compaction_plan_init(tau_compaction_plan *plan);
void tau_compaction_plan_free(tau_compaction_plan *plan);

/* Rough token estimate: four characters per token plus per-content overhead. */
size_t tau_compaction_estimate_tokens(const tau_ai_message *messages, size_t len);

/*
 * Plan a compaction for the active branch. The plan is invalid when there is
 * no user turn old enough to summarize. Messages in the plan are deep copies.
 */
int tau_compaction_plan_session(const tau_session *session, size_t keep_recent_tokens,
								tau_compaction_plan *out, tau_err *err);

bool tau_compaction_should_compact(size_t context_tokens, size_t context_window,
								   const tau_settings *settings);

/*
 * Generate a summary with a one-shot provider call. No tools are offered.
 * `previous_summary` and `custom_instructions` are optional.
 */
int tau_compaction_summarize(const tau_ai_provider *provider, const char *base_url,
							 const char *api_key, const char *provider_id,
							 const char *model_id, const tau_ai_message *messages,
							 size_t message_len, const char *thinking_level,
							 const char *previous_summary,
							 const char *custom_instructions, tau_str *summary,
							 tau_ai_usage *usage, tau_err *err);

int tau_compaction_apply(tau_session *session, const tau_compaction_plan *plan,
						 const char *summary, const tau_ai_usage *usage, char **out_id,
						 tau_err *err);

#endif
