#include "platform/thread.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct tau_mutex {
	pthread_mutex_t impl;
};

struct tau_cond {
	pthread_cond_t impl;
};

struct tau_thread {
	pthread_t impl;
};

static int thread_error(tau_err *err, const char *what, int code) {
	tau_err_set(err, TAU_ERR_IO, "thread", "%s: %s", what, strerror(code));
	return TAU_ERR_IO;
}

int tau_mutex_init(tau_mutex **out, tau_err *err) {
	tau_mutex *mutex;
	int rc;

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "thread", "null mutex output");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	mutex = (tau_mutex *)calloc(1, sizeof(*mutex));
	if (mutex == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "thread", "out of memory creating mutex");
		return TAU_ERR_NOMEM;
	}
	rc = pthread_mutex_init(&mutex->impl, NULL);
	if (rc != 0) {
		free(mutex);
		return thread_error(err, "pthread_mutex_init", rc);
	}
	*out = mutex;
	return TAU_OK;
}

void tau_mutex_free(tau_mutex *mutex) {
	if (mutex == NULL) {
		return;
	}
	(void)pthread_mutex_destroy(&mutex->impl);
	free(mutex);
}

void tau_mutex_lock(tau_mutex *mutex) {
	if (mutex != NULL) {
		(void)pthread_mutex_lock(&mutex->impl);
	}
}

void tau_mutex_unlock(tau_mutex *mutex) {
	if (mutex != NULL) {
		(void)pthread_mutex_unlock(&mutex->impl);
	}
}

int tau_cond_init(tau_cond **out, tau_err *err) {
	tau_cond *cond;
	int rc;

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "thread", "null condition output");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	cond = (tau_cond *)calloc(1, sizeof(*cond));
	if (cond == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "thread", "out of memory creating condition");
		return TAU_ERR_NOMEM;
	}
	rc = pthread_cond_init(&cond->impl, NULL);
	if (rc != 0) {
		free(cond);
		return thread_error(err, "pthread_cond_init", rc);
	}
	*out = cond;
	return TAU_OK;
}

void tau_cond_free(tau_cond *cond) {
	if (cond == NULL) {
		return;
	}
	(void)pthread_cond_destroy(&cond->impl);
	free(cond);
}

int tau_cond_wait(tau_cond *cond, tau_mutex *mutex, tau_err *err) {
	int rc;

	if (cond == NULL || mutex == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "thread", "null condition or mutex");
		return TAU_ERR_INVALID;
	}
	rc = pthread_cond_wait(&cond->impl, &mutex->impl);
	if (rc != 0) {
		return thread_error(err, "pthread_cond_wait", rc);
	}
	return TAU_OK;
}

int tau_cond_timedwait(tau_cond *cond, tau_mutex *mutex, uint32_t timeout_ms, tau_err *err) {
	struct timespec deadline;
	uint64_t nanos;
	int rc;

	if (cond == NULL || mutex == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "thread", "null condition or mutex");
		return TAU_ERR_INVALID;
	}
	if (clock_gettime(CLOCK_REALTIME, &deadline) != 0) {
		return thread_error(err, "clock_gettime", errno);
	}
	nanos = (uint64_t)deadline.tv_nsec + (uint64_t)(timeout_ms % 1000u) * 1000000u;
	deadline.tv_sec += (time_t)(timeout_ms / 1000u) + (time_t)(nanos / 1000000000u);
	deadline.tv_nsec = (long)(nanos % 1000000000u);
	rc = pthread_cond_timedwait(&cond->impl, &mutex->impl, &deadline);
	if (rc == ETIMEDOUT) {
		tau_err_clear(err);
		return TAU_ERR_TIMEOUT;
	}
	if (rc != 0) {
		return thread_error(err, "pthread_cond_timedwait", rc);
	}
	return TAU_OK;
}

void tau_cond_signal(tau_cond *cond) {
	if (cond != NULL) {
		(void)pthread_cond_signal(&cond->impl);
	}
}

int tau_thread_start(tau_thread **out, void *(*fn)(void *), void *arg, tau_err *err) {
	tau_thread *thread;
	int rc;

	if (out == NULL || fn == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "thread", "null thread output or function");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	thread = (tau_thread *)calloc(1, sizeof(*thread));
	if (thread == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "thread", "out of memory creating thread");
		return TAU_ERR_NOMEM;
	}
	rc = pthread_create(&thread->impl, NULL, fn, arg);
	if (rc != 0) {
		free(thread);
		return thread_error(err, "pthread_create", rc);
	}
	*out = thread;
	return TAU_OK;
}

int tau_thread_join(tau_thread *thread, tau_err *err) {
	int rc;

	if (thread == NULL) {
		return TAU_OK;
	}
	rc = pthread_join(thread->impl, NULL);
	free(thread);
	if (rc != 0) {
		return thread_error(err, "pthread_join", rc);
	}
	return TAU_OK;
}
