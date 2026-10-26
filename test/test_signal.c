#include "platform/signal.h"
#include "test.h"

#include <signal.h>

static volatile sig_atomic_t seen_signal = 0;

static void record_signal(int signo) {
	seen_signal = signo;
}

int main(void) {
	tau_signal_guard guard;
	tau_err err;
	int rc;

	tau_err_clear(&err);
	seen_signal = 0;
	rc = tau_signal_guard_install(&guard, record_signal, &err);
	TAU_CHECK_INT_EQ(rc, TAU_OK);
	if (rc == TAU_OK) {
		TAU_CHECK_INT_EQ(raise(SIGTERM), 0);
		TAU_CHECK_INT_EQ(seen_signal, SIGTERM);
		seen_signal = 0;
		TAU_CHECK_INT_EQ(raise(SIGINT), 0);
		TAU_CHECK_INT_EQ(seen_signal, SIGINT);
		seen_signal = 0;
		TAU_CHECK_INT_EQ(raise(SIGHUP), 0);
		TAU_CHECK_INT_EQ(seen_signal, SIGHUP);
		seen_signal = 0;
		TAU_CHECK_INT_EQ(raise(SIGPIPE), 0);
		TAU_CHECK_INT_EQ(seen_signal, 0);
		tau_signal_guard_restore(&guard);
	}
	TAU_CHECK_INT_EQ(tau_signal_guard_install(NULL, record_signal, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_signal_guard_install(&guard, NULL, &err), TAU_ERR_INVALID);
	tau_signal_guard_restore(NULL);
	TAU_TEST_REPORT("test_signal");
}
