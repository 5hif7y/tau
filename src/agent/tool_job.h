#ifndef TAU_AGENT_TOOL_JOB_H
#define TAU_AGENT_TOOL_JOB_H

#include "agent/types.h"

/* Internal helpers used by the agent loop to create and wait for async jobs. */
tau_agent_tool_job *tau_agent__tool_job_new(tau_agent_tool_result *result,
											tau_agent_tool_cancel_fn cancel,
											void *cancel_ctx, tau_err *err);
void tau_agent__tool_job_free(tau_agent_tool_job *job);
int tau_agent__tool_job_wait(tau_agent_tool_job *job, const volatile bool *aborted,
							 tau_err *err);

#endif
