#ifndef TAU_CODING_EXPORT_HTML_H
#define TAU_CODING_EXPORT_HTML_H

#include "coding/session.h"
#include "core/err.h"

/*
 * Export the active branch of a file-backed session to a self-contained HTML
 * document. When output_path is NULL or empty, the file is named
 * tau-session-<session-basename>.html in cwd. Relative output paths are
 * resolved against cwd. On success *out_path receives a malloc'd absolute path.
 *
 * This first slice renders the transcript server-side. It does not yet bundle
 * pi's interactive template, themes, Markdown renderer, or tool renderers.
 */
int tau_export_html(const tau_session *session, const char *output_path, const char *cwd,
					char **out_path, tau_err *err);

#endif
