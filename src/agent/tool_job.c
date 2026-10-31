#include "agent/tool_job.h"

#include <stdlib.h>

#include "platform/thread.h"

struct tau_agent_tool_job {
	tau_mutex *mutex;
	tau_cond *cond;
	tau_agent_tool_result *result;
	tau_agent_tool_cancel_fn cancel;
	void *cancel_ctx;
	bool done;
	bool aborted;
};

tau_agent_tool_job *tau_agent__tool_job_new(tau_agent_tool_result *result,
											tau_agent_tool_cancel_fn cancel,
											void *cancel_ctx, tau_err *err) {
	tau_agent_tool_job *job;
	int rc;

	if (result == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null tool result");
		return NULL;
	}
	job = (tau_agent_tool_job *)calloc(1, sizeof(*job));
	if (job == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "agent", "out of memory creating tool job");
		return NULL;
	}
	job->result = result;
	job->cancel = cancel;
	job->cancel_ctx = cancel_ctx;
	rc = tau_mutex_init(&job->mutex, err);
	if (rc == TAU_OK) {
		rc = tau_cond_init(&job->cond, err);
	}
	if (rc != TAU_OK) {
		tau_mutex_free(job->mutex);
		tau_cond_free(job->cond);
		free(job);
		return NULL;
	}
	return job;
}

void tau_agent__tool_job_free(tau_agent_tool_job *job) {
	if (job == NULL) {
		return;
	}
	tau_mutex_free(job->mutex);
	tau_cond_free(job->cond);
	free(job);
}

int tau_agent_tool_job_complete(tau_agent_tool_job *job) {
	if (job == NULL) {
		return TAU_ERR_INVALID;
	}
	tau_mutex_lock(job->mutex);
	job->done = true;
	tau_cond_signal(job->cond);
	tau_mutex_unlock(job->mutex);
	return TAU_OK;
}

bool tau_agent_tool_job_aborted(tau_agent_tool_job *job) {
	bool aborted;

	if (job == NULL) {
		return false;
	}
	tau_mutex_lock(job->mutex);
	aborted = job->aborted;
	tau_mutex_unlock(job->mutex);
	return aborted;
}

int tau_agent__tool_job_wait(tau_agent_tool_job *job, const volatile bool *aborted,
							 tau_err *err) {
	if (job == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "agent", "null tool job");
		return TAU_ERR_INVALID;
	}
	for (;;) {
		tau_agent_tool_cancel_fn cancel = NULL;
		void *cancel_ctx = NULL;
		bool notify = false;
		tau_err wait_err;
		int rc;

		tau_mutex_lock(job->mutex);
		if (job->done) {
			tau_mutex_unlock(job->mutex);
			return TAU_OK;
		}
		if (aborted != NULL && *aborted && !job->aborted) {
			job->aborted = true;
			cancel = job->cancel;
			cancel_ctx = job->cancel_ctx;
			notify = cancel != NULL;
		}
		tau_mutex_unlock(job->mutex);

		if (notify) {
			cancel(job, cancel_ctx);
		}

		tau_mutex_lock(job->mutex);
		if (job->done) {
			tau_mutex_unlock(job->mutex);
			return TAU_OK;
		}
		tau_err_clear(&wait_err);
		rc = tau_cond_timedwait(job->cond, job->mutex, 50u, &wait_err);
		tau_mutex_unlock(job->mutex);
		if (rc != TAU_OK && rc != TAU_ERR_TIMEOUT) {
			if (err != NULL) {
				*err = wait_err;
			}
			return rc;
		}
	}
}
