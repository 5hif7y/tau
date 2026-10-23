#ifndef TAU_CORE_SCHED_H
#define TAU_CORE_SCHED_H

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"

typedef struct tau_sched {
	void *impl;
} tau_sched;

typedef void (*tau_sched_fd_cb)(int fd, short revents, void *ctx);
typedef void (*tau_sched_timer_cb)(void *ctx);
typedef void (*tau_sched_post_cb)(void *ctx);

int tau_sched_init(tau_sched *sched, tau_err *err);
void tau_sched_free(tau_sched *sched);
int tau_sched_watch(tau_sched *sched, int fd, short events, tau_sched_fd_cb cb, void *ctx, tau_err *err);
int tau_sched_unwatch(tau_sched *sched, int fd);
int tau_sched_timer(tau_sched *sched, uint64_t deadline_ms, tau_sched_timer_cb cb, void *ctx,
					uint64_t *id, tau_err *err);
int tau_sched_cancel_timer(tau_sched *sched, uint64_t id);
int tau_sched_post(tau_sched *sched, tau_sched_post_cb cb, void *ctx, tau_err *err);
int tau_sched_run(tau_sched *sched);
void tau_sched_stop(tau_sched *sched);

#endif
