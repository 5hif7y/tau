#ifndef TAU_CODING_BASH_EXEC_H
#define TAU_CODING_BASH_EXEC_H

#include <stdbool.h>
#include <stddef.h>

#include "core/err.h"

/*
 * Result of executing a shell command for RPC and future interactive modes.
 * Output is sanitized (ANSI stripped, control bytes removed, newlines
 * normalized) and tail-truncated to the last 2000 lines or 50 KiB.
 */
typedef struct {
	char *output;
	size_t output_len;
	int exit_code;
	bool has_exit_code;
	bool cancelled;
	bool truncated;
	char *full_output_path;
} tau_bash_result;

/*
 * Streaming callbacks for tau_bash_execute_ex(). `on_output` receives
 * sanitized text as it becomes available and may return a TAU_ERR_* code to
 * stop the process. `should_abort` is polled while the process runs.
 */
typedef int (*tau_bash_output_fn)(const char *text, size_t len, void *ctx);
typedef bool (*tau_bash_abort_fn)(void *ctx);

typedef struct {
	tau_bash_output_fn on_output;
	void *on_output_ctx;
	tau_bash_abort_fn should_abort;
	void *should_abort_ctx;
} tau_bash_options;

void tau_bash_result_init(tau_bash_result *result);
void tau_bash_result_free(tau_bash_result *result);

/*
 * Run command through /bin/bash -c in cwd, capturing combined stdout and
 * stderr. Commands have no timeout. On truncation the full sanitized output is
 * written to a temporary file and exposed through full_output_path.
 */
int tau_bash_execute(const char *command, const char *cwd, tau_bash_result *out,
					 tau_err *err);

/*
 * Streaming/cancellable variant. `options` may be NULL. Cancellation kills the
 * process group, keeps partial output, and leaves has_exit_code false.
 */
int tau_bash_execute_ex(const char *command, const char *cwd, const tau_bash_options *options,
						tau_bash_result *out, tau_err *err);

#endif
