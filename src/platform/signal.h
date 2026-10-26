#ifndef TAU_PLATFORM_SIGNAL_H
#define TAU_PLATFORM_SIGNAL_H

#include "core/err.h"

#include <signal.h>
#include <stdbool.h>

/*
 * Signal guard for the RPC loop. Install replaces SIGINT, SIGTERM and SIGHUP
 * with the caller's handler, ignores SIGPIPE, and restores the previous actions
 * with tau_signal_guard_restore(). The handler must only touch
 * async-signal-safe state, normally a volatile sig_atomic_t flag.
 */
typedef struct {
	struct sigaction old_int;
	struct sigaction old_term;
	struct sigaction old_hup;
	struct sigaction old_pipe;
	bool int_set;
	bool term_set;
	bool hup_set;
	bool pipe_set;
} tau_signal_guard;

typedef void (*tau_signal_handler)(int signo);

int tau_signal_guard_install(tau_signal_guard *guard, tau_signal_handler handler,
							 tau_err *err);
void tau_signal_guard_restore(tau_signal_guard *guard);

#endif
