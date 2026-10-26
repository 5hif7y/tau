#ifndef TAU_CODING_TRUST_H
#define TAU_CODING_TRUST_H

#include <stdbool.h>

#include "core/err.h"

/* Global defaultProjectTrust setting. */
typedef enum {
	TAU_PROJECT_TRUST_ASK,
	TAU_PROJECT_TRUST_ALWAYS,
	TAU_PROJECT_TRUST_NEVER
} tau_default_project_trust;

/*
 * True when cwd has project-local resources that pi gates behind project
 * trust. tau checks the .pi entries it can load plus the other names pi
 * treats as trust-requiring (mcp.json, extensions, themes).
 */
int tau_project_trust_required(const char *cwd, bool *required, tau_err *err);

/*
 * Look up the nearest saved decision for cwd in <agent_dir>/trust.json.
 * The store maps canonical paths to true/false; null entries are ignored.
 * found is false when the file or a matching ancestor is absent.
 */
int tau_trust_store_get(const char *agent_dir, const char *cwd, bool *trusted, bool *found,
						tau_err *err);

/*
 * Resolve project trust for a non-interactive run. An explicit --approve or
 * --no-approve override wins; otherwise trust-requiring resources consult the
 * trust store and then default_trust. With no UI, ASK means untrusted.
 */
int tau_project_trust_resolve(const char *cwd, const char *agent_dir, bool has_override,
							  bool override_value, tau_default_project_trust default_trust,
							  bool *trusted, tau_err *err);

#endif
