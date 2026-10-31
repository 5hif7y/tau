#ifndef TAU_PLATFORM_THREAD_H
#define TAU_PLATFORM_THREAD_H

#include <stdint.h>

#include "core/err.h"

/*
 * Minimal POSIX thread primitives for the RPC input reader. The agent, session
 * and stdout remain owned by the main thread; this layer only exists so stdin
 * can be read while a prompt is running.
 */
typedef struct tau_mutex tau_mutex;
typedef struct tau_cond tau_cond;
typedef struct tau_thread tau_thread;

int tau_mutex_init(tau_mutex **out, tau_err *err);
void tau_mutex_free(tau_mutex *mutex);
void tau_mutex_lock(tau_mutex *mutex);
void tau_mutex_unlock(tau_mutex *mutex);

int tau_cond_init(tau_cond **out, tau_err *err);
void tau_cond_free(tau_cond *cond);
int tau_cond_wait(tau_cond *cond, tau_mutex *mutex, tau_err *err);
/* Wait at most timeout_ms. Returns TAU_ERR_TIMEOUT when the deadline expires. */
int tau_cond_timedwait(tau_cond *cond, tau_mutex *mutex, uint32_t timeout_ms, tau_err *err);
void tau_cond_signal(tau_cond *cond);

int tau_thread_start(tau_thread **out, void *(*fn)(void *), void *arg, tau_err *err);
/* Join and free the handle. Safe to call once after a successful start. */
int tau_thread_join(tau_thread *thread, tau_err *err);

#endif
