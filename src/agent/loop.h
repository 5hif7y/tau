#ifndef TAU_AGENT_LOOP_H
#define TAU_AGENT_LOOP_H

#include "agent/types.h"

int tau_agent_loop(tau_agent *agent, const tau_ai_message *prompts, size_t prompt_len,
				   tau_err *err);
int tau_agent_loop_continue(tau_agent *agent, tau_err *err);

#endif
