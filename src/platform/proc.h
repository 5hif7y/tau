#ifndef TAU_PLATFORM_PROC_H
#define TAU_PLATFORM_PROC_H

#include "core/err.h"
#include "core/str.h"

long tau_proc_pid(void);
int tau_proc_cwd(tau_str *out, tau_err *err);
int tau_proc_exe(tau_str *out, tau_err *err);

#endif
