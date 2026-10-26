#ifndef TAU_CODING_SETTINGS_H
#define TAU_CODING_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>

#include "coding/trust.h"
#include "core/err.h"
#include "core/str.h"

/*
 * Minimal settings subset used by the non-interactive coding agent.
 *
 * Global settings live in $TAU_CODING_AGENT_DIR/settings.json (with
 * $PI_CODING_AGENT_DIR as a compatibility fallback). Project settings live in
 * <cwd>/.pi/settings.json and override the global layer. Unknown keys are
 * ignored.
 *
 * Project settings are loaded only when the project is trusted. The global
 * defaultProjectTrust setting controls the non-interactive fallback.
 */
typedef struct {
	char *default_provider;
	char *default_model;
	char *default_thinking_level;
	char **default_tools;
	size_t default_tool_count;
	bool compaction_enabled;
	size_t compaction_reserve_tokens;
	size_t compaction_keep_recent_tokens;
	tau_default_project_trust default_project_trust;
} tau_settings;

void tau_settings_init(tau_settings *settings);
void tau_settings_free(tau_settings *settings);

/* Resolve the agent configuration directory. */
int tau_settings_agent_dir(tau_str *out, tau_err *err);

/* Load global and project settings. settings must have been initialized. */
int tau_settings_load(const char *cwd, tau_settings *settings, tau_err *err);

/* Load global settings always, and project settings only when trusted. */
int tau_settings_load_trusted(const char *cwd, bool project_trusted, tau_settings *settings,
							  tau_err *err);

#endif
