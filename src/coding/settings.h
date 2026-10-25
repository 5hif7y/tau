#ifndef TAU_CODING_SETTINGS_H
#define TAU_CODING_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>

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
 * This port does not implement pi's project-trust prompt: project settings are
 * loaded unconditionally. See docs/PORT-PLAN.md.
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
} tau_settings;

void tau_settings_init(tau_settings *settings);
void tau_settings_free(tau_settings *settings);

/* Resolve the agent configuration directory. */
int tau_settings_agent_dir(tau_str *out, tau_err *err);

/* Load global and project settings. settings must have been initialized. */
int tau_settings_load(const char *cwd, tau_settings *settings, tau_err *err);

#endif
