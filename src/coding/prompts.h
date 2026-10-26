#ifndef TAU_CODING_PROMPTS_H
#define TAU_CODING_PROMPTS_H

#include <stdbool.h>
#include <stddef.h>

#include "core/err.h"
#include "core/str.h"

typedef struct {
	char *name;
	char *description;
	char *argument_hint;
	char *content;
	char *file_path;
} tau_prompt_template;

typedef struct {
	tau_prompt_template *items;
	size_t len;
	size_t cap;
} tau_prompt_templates;

void tau_prompt_templates_init(tau_prompt_templates *templates);
void tau_prompt_templates_free(tau_prompt_templates *templates);

/*
 * Load prompt templates from the global agent directory, the project .pi
 * directory, and explicit files or directories. Directories are scanned
 * non-recursively for *.md files. Missing paths are ignored. `out` must be
 * initialized and empty; the loader initializes it again before filling it.
 */
int tau_prompt_templates_load(const char *cwd, const char *agent_dir,
							  const char *const *paths, size_t path_count,
							  bool include_defaults, tau_prompt_templates *out,
							  tau_err *err);

/*
 * Like tau_prompt_templates_load, but skips the project .pi/prompts directory
 * when project_trusted is false. Global and explicit paths are always loaded.
 */
int tau_prompt_templates_load_trusted(const char *cwd, const char *agent_dir,
									  const char *const *paths, size_t path_count,
									  bool include_defaults, bool project_trusted,
									  tau_prompt_templates *out, tau_err *err);

/*
 * Expand a leading /name command using the first matching template. Sets
 * expanded=true only when a template matched; otherwise the input is left
 * unchanged and out is empty.
 */
int tau_prompt_expand(const char *text, const tau_prompt_templates *templates, tau_str *out,
					  bool *expanded, tau_err *err);

#endif
