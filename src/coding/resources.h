#ifndef TAU_CODING_RESOURCES_H
#define TAU_CODING_RESOURCES_H

#include <stdbool.h>
#include <stddef.h>

#include "agent/types.h"
#include "core/err.h"
#include "core/str.h"
#include "coding/skills.h"

typedef struct {
	char *path;
	char *content;
} tau_context_file;

typedef struct {
	tau_context_file *files;
	size_t len;
} tau_context_files;

void tau_context_files_init(tau_context_files *files);
void tau_context_files_free(tau_context_files *files);

/*
 * Load the global AGENTS/CLAUDE file from the agent directory and the nearest
 * AGENTS/CLAUDE file from every ancestor of cwd, ordered root-to-cwd. The
 * first matching candidate in a directory wins.
 */
int tau_context_files_load(const char *cwd, const char *agent_dir, tau_context_files *files,
						   tau_err *err);

/* Read a prompt from a file when input names an existing file, else use it literally. */
int tau_prompt_resolve_input(const char *input, tau_str *out, tau_err *err);

/* Load .pi/<filename> (project) or <agent_dir>/<filename> (global). */
int tau_prompt_file_load(const char *cwd, const char *agent_dir, const char *filename,
						 tau_str *out, bool *found, tau_err *err);

/* Like tau_prompt_file_load, but ignores the project file when untrusted. */
int tau_prompt_file_load_trusted(const char *cwd, const char *agent_dir, const char *filename,
								 bool project_trusted, tau_str *out, bool *found, tau_err *err);

/*
 * Compose the default coding-agent system prompt. A non-empty custom prompt
 * replaces the default preamble and skips the generated tools/rules sections,
 * matching pi. Project context, skills, the append addendum, and cwd are still
 * added.
 */
int tau_system_prompt_build(const char *custom_prompt, const char *append_prompt,
							const tau_context_files *context, const tau_skills *skills,
							const tau_agent_tool *tools, size_t tool_count, const char *cwd,
							tau_str *out, tau_err *err);

#endif
