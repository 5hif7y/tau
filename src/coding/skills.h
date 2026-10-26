#ifndef TAU_CODING_SKILLS_H
#define TAU_CODING_SKILLS_H

#include <stdbool.h>
#include <stddef.h>

#include "core/err.h"
#include "core/str.h"

typedef struct {
	char *name;
	char *description;
	char *file_path;
	char *base_dir;
	bool disable_model_invocation;
} tau_skill;

typedef struct {
	tau_skill *items;
	size_t len;
} tau_skills;

void tau_skills_init(tau_skills *skills);
void tau_skills_free(tau_skills *skills);

/*
 * Load skills from the global agent skills directory, the project .pi/skills
 * directory, and explicit files or directories. A directory containing
 * SKILL.md is a skill root and is not scanned further; otherwise direct .md
 * children are loaded and subdirectories are searched recursively. Missing
 * paths are ignored. `out` must be initialized and empty.
 */
int tau_skills_load(const char *cwd, const char *agent_dir, const char *const *paths,
					size_t path_count, bool include_defaults, tau_skills *out,
					tau_err *err);

/*
 * Like tau_skills_load, but skips the project .pi/skills directory when
 * project_trusted is false. Global and explicit paths are always loaded.
 */
int tau_skills_load_trusted(const char *cwd, const char *agent_dir, const char *const *paths,
							size_t path_count, bool include_defaults, bool project_trusted,
							tau_skills *out, tau_err *err);

/*
 * Format visible skills for the system prompt. Skills with
 * disable-model-invocation=true are omitted. `file_read_tool` should be
 * "read", "bash", or NULL for an indirect reader.
 */
int tau_skills_format_prompt(const tau_skills *skills, const char *file_read_tool,
							 tau_str *out, tau_err *err);

/*
 * Expand a leading /skill:name command using the first matching skill. The
 * skill body is wrapped in a <skill> block and optional arguments are appended.
 * Sets expanded=true only when a skill matched; otherwise the input is left
 * unchanged and out is empty.
 */
int tau_skill_expand(const char *text, const tau_skills *skills, tau_str *out,
					 bool *expanded, tau_err *err);

#endif
