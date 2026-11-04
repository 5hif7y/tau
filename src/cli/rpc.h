#ifndef TAU_CLI_RPC_H
#define TAU_CLI_RPC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ai/auth.h"
#include "ai/faux.h"
#include "ai/model.h"
#include "ai/provider.h"
#include "coding/prompts.h"
#include "coding/session.h"
#include "coding/settings.h"
#include "coding/skills.h"
#include "coding/tools.h"
#include "core/err.h"

/*
 * Resources borrowed from cmd_agent for the lifetime of the RPC loop. The
 * session, provider, tools, skills and system prompt are already initialized
 * by the CLI setup path.
 */
typedef struct {
	tau_session *session;
	tau_session **session_slot;
	const char *cwd;
	tau_str *session_dir;
	bool no_session;
	tau_settings *settings;
	tau_skills *skills;
	tau_prompt_templates *prompt_templates;
	tau_agent_tool *tool_list;
	size_t tool_count;
	const char *system_prompt;
	const tau_ai_provider *provider;
	const char *base_url;
	const char *api_key;
	tau_ai_model_spec spec;
	const tau_ai_model *model_info;
	uint32_t max_tokens;
	uint32_t max_tokens_override;
	bool use_faux;
	/* Optional extension host for UI requests in RPC mode. */
	struct tau_extension_host *extension_host;

	/* Model switching state. The CLI owns auth, faux and their flags. */
	tau_ai_auth *auth;
	const char *api_key_opt;
	bool no_auth;
	const char *base_url_override;
	tau_ai_faux *faux;
	bool *faux_ready;
	const char *faux_text;
	tau_ai_provider faux_provider;

	tau_ai_faux *compaction_faux;
	bool *compaction_faux_ready;
} tau_rpc_runtime;

/* Run the JSONL stdin/stdout RPC loop until EOF. */
int tau_rpc_loop(tau_rpc_runtime *runtime, tau_err *err);

#endif
