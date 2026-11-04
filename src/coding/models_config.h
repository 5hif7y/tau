#ifndef TAU_CODING_MODELS_CONFIG_H
#define TAU_CODING_MODELS_CONFIG_H

#include <stdbool.h>

#include "core/err.h"

/*
 * Load user model definitions from models.json (pi-compatible subset).
 *
 * Global: <agent_dir>/models.json, where agent_dir is $TAU_CODING_AGENT_DIR,
 * $PI_CODING_AGENT_DIR or ~/.pi/agent. Project: <cwd>/.pi/models.json, only
 * when the project is trusted. Project entries override global ones.
 *
 * Supported shape:
 *   {
 *     "providers": {
 *       "ollama": {
 *         "baseUrl": "http://127.0.0.1:11434/v1",
 *         "api": "openai-completions",
 *         "apiKey": "$OLLAMA_API_KEY",   // optional
 *         "authHeader": false,           // default false (keyless)
 *         "models": [
 *           {"id": "llama3.1", "name": "Llama 3.1", "contextWindow": 131072,
 *            "maxTokens": 8192, "reasoning": false, "input": ["text"]}
 *         ]
 *       }
 *     }
 *   }
 *
 * `api` is one of openai-completions, openai-responses or anthropic-messages.
 * `headers`, `compat`, `modelOverrides` and `!command` API keys are accepted
 * by pi but not implemented here yet; they are ignored (headers/compat) or
 * rejected (!cmd).
 *
 * The loader resets previously registered custom models first, so call it
 * once per process after settings/trust are known.
 */
int tau_models_config_load(const char *cwd, const char *agent_dir, bool project_trusted,
						   tau_err *err);

/* Drop the custom models registered by the last load. */
void tau_models_config_reset(void);

#endif
