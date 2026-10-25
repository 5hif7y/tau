#ifndef TAU_PLATFORM_PROC_H
#define TAU_PLATFORM_PROC_H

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

#endif
