#ifndef TAU_CODING_ATTACHMENTS_H
#define TAU_CODING_ATTACHMENTS_H

#include <stddef.h>

#include "ai/model.h"
#include "ai/types.h"
#include "core/err.h"

/*
 * Build a user message from pi-style @file CLI arguments.
 *
 * Text files are embedded as `<file name="absolutePath">\n...\n</file>\n`.
 * Supported images are normalized to the model's inline limits, attached as
 * image content, and referenced by a file tag containing any resize or
 * conversion hints. Empty files are skipped. Missing or unreadable files are
 * fatal. The prompt is appended after the file text without an extra separator,
 * matching pi's initial-message assembly.
 *
 * The caller owns message and must release it with tau_ai_message_free().
 */
int tau_attachments_build_message(const char *cwd, const char *const *paths, size_t path_count,
								  const tau_ai_model *model, const char *prompt,
								  tau_ai_message *message, tau_err *err);

#endif
