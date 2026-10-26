#include "platform/signal.h"

#include <errno.h>
#include <string.h>

static int install_action(int signo, const struct sigaction *action,
						  struct sigaction *old, bool *set, tau_err *err) {
	if (sigaction(signo, action, old) != 0) {
		tau_err_set(err, TAU_ERR_IO, "signal", "failed to install signal %d: %s", signo,
					strerror(errno));
		return TAU_ERR_IO;
	}
	*set = true;
	return TAU_OK;
}

int tau_signal_guard_install(tau_signal_guard *guard, tau_signal_handler handler,
							 tau_err *err) {
	struct sigaction action;
	int rc;

	if (guard == NULL || handler == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "signal", "null signal guard or handler");
		return TAU_ERR_INVALID;
	}
	memset(guard, 0, sizeof(*guard));
	memset(&action, 0, sizeof(action));
	action.sa_handler = handler;
	sigemptyset(&action.sa_mask);
	action.sa_flags = 0;
	rc = install_action(SIGINT, &action, &guard->old_int, &guard->int_set, err);
	if (rc != TAU_OK) {
		return rc;
	}
	rc = install_action(SIGTERM, &action, &guard->old_term, &guard->term_set, err);
	if (rc != TAU_OK) {
		tau_signal_guard_restore(guard);
		return rc;
	}
	rc = install_action(SIGHUP, &action, &guard->old_hup, &guard->hup_set, err);
	if (rc != TAU_OK) {
		tau_signal_guard_restore(guard);
		return rc;
	}
	memset(&action, 0, sizeof(action));
	action.sa_handler = SIG_IGN;
	sigemptyset(&action.sa_mask);
	action.sa_flags = 0;
	rc = install_action(SIGPIPE, &action, &guard->old_pipe, &guard->pipe_set, err);
	if (rc != TAU_OK) {
		tau_signal_guard_restore(guard);
		return rc;
	}
	return TAU_OK;
}

void tau_signal_guard_restore(tau_signal_guard *guard) {
	if (guard == NULL) {
		return;
	}
	if (guard->pipe_set) {
		(void)sigaction(SIGPIPE, &guard->old_pipe, NULL);
	}
	if (guard->hup_set) {
		(void)sigaction(SIGHUP, &guard->old_hup, NULL);
	}
	if (guard->term_set) {
		(void)sigaction(SIGTERM, &guard->old_term, NULL);
	}
	if (guard->int_set) {
		(void)sigaction(SIGINT, &guard->old_int, NULL);
	}
	memset(guard, 0, sizeof(*guard));
}
