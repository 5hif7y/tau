#ifndef TAU_CODING_TOOLS_H
#define TAU_CODING_TOOLS_H

#include <stddef.h>

#include "agent/types.h"
#include "core/err.h"
#include "core/str.h"

#define TAU_CODING_DEFAULT_MAX_LINES 2000
#define TAU_CODING_DEFAULT_MAX_BYTES (50u * 1024u)

/*
 * Shared state for the built-in coding tools. The struct must outlive every
 * agent that borrows tools created from it.
 */
typedef struct {
	tau_str cwd;
	size_t max_read_lines;
	size_t max_read_bytes;
} tau_coding_tools;

void tau_coding_tools_init(tau_coding_tools *tools);
void tau_coding_tools_free(tau_coding_tools *tools);
int tau_coding_tools_set_cwd(tau_coding_tools *tools, const char *cwd, tau_err *err);
void tau_coding_tools_set_read_limits(tau_coding_tools *tools, size_t max_lines,
									  size_t max_bytes);

/*
 * Fill out[0..] with the built-in read/write/edit/ls/find/grep/bash tools.
 * The caller owns the array; tau_agent_new copies the tool structs and borrows
 * the tools pointer only through userdata.
 */
int tau_coding_tools_make(tau_coding_tools *tools, tau_agent_tool *out, size_t cap,
						  size_t *out_len, tau_err *err);

/*
 * Filter a tool array in place. allow_csv/deny_csv are comma-separated names or
 * simple globs ("read", "re*", "*"). allow_csv may instead contain only +name
 * and -name modifiers. no_tools clears the selection.
 */
int tau_coding_tools_select(tau_agent_tool *tools, size_t *count, const char *allow_csv,
							const char *deny_csv, bool no_tools, tau_err *err);

#endif
