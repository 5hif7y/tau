#ifndef TAU_PLATFORM_PROC_H
#define TAU_PLATFORM_PROC_H

#include <stdbool.h>
#include <stddef.h>

#include "core/buf.h"
#include "core/err.h"
#include "core/str.h"

long tau_proc_pid(void);
int tau_proc_cwd(tau_str *out, tau_err *err);
int tau_proc_exe(tau_str *out, tau_err *err);

/*
 * Run a command through /bin/bash -c in cwd, capturing combined stdout and
 * stderr. A timeout_ms of 0 disables the timeout. On timeout the process group
 * is killed, partial output is kept, and TAU_ERR_TIMEOUT is returned.
 */
int tau_proc_run(const char *command, const char *cwd, unsigned timeout_ms, tau_buf *output,
				 int *exit_code, tau_err *err);

/*
 * Streaming variant. `on_output` receives raw combined stdout/stderr chunks as
 * they arrive and may return a TAU_ERR_* code to stop the process. The callback
 * must set `err` before returning a failure. `should_abort` is polled roughly
 * every 100 ms; when it returns true the process group is killed, partial output
 * is delivered, and `cancelled` is set. Both callbacks are optional.
 */
typedef int (*tau_proc_output_fn)(const void *data, size_t len, void *ctx);
typedef bool (*tau_proc_abort_fn)(void *ctx);

int tau_proc_run_stream(const char *command, const char *cwd, unsigned timeout_ms,
						tau_proc_output_fn on_output, void *output_ctx,
						tau_proc_abort_fn should_abort, void *abort_ctx,
						int *exit_code, bool *cancelled, tau_err *err);

#endif
