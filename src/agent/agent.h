#ifndef TAU_AGENT_AGENT_H
#define TAU_AGENT_AGENT_H

#include "agent/types.h"

tau_agent *tau_agent_new(const tau_agent_config *config, tau_err *err);
void tau_agent_free(tau_agent *agent);

int tau_agent_prompt(tau_agent *agent, const char *text, tau_err *err);
int tau_agent_prompt_message(tau_agent *agent, const tau_ai_message *message, tau_err *err);
/*
 * Continue from the current transcript. If the last message is an assistant
 * message, first drain queued steering, then follow-up; otherwise this behaves
 * like tau_agent_loop_continue().
 */
int tau_agent_continue(tau_agent *agent, tau_err *err);

/*
 * Request cooperative cancellation. Safe from an agent event callback; the
 * active provider stream stops at its next SSE event and skips retries.
 */
void tau_agent_abort(tau_agent *agent);
bool tau_agent_aborted(const tau_agent *agent);
bool tau_agent_is_streaming(const tau_agent *agent);

int tau_agent_steer(tau_agent *agent, const tau_ai_message *message, tau_err *err);
int tau_agent_follow_up(tau_agent *agent, const tau_ai_message *message, tau_err *err);
/* Drop pending steering and follow-up messages. Safe from an event callback. */
void tau_agent_clear_queues(tau_agent *agent);

/*
 * Full, append-only event transcript. prepare_next_turn context replacement
 * changes only the provider-visible conversation; it never removes messages
 * from this transcript.
 */
const tau_ai_message *tau_agent_messages(const tau_agent *agent);
size_t tau_agent_message_count(const tau_agent *agent);

/*
 * Seed the transcript and provider-visible context with already-persisted
 * messages. No lifecycle events are emitted; the next prompt starts from this
 * history. Copies are made, so the input can be freed immediately.
 */
int tau_agent_append_messages(tau_agent *agent, const tau_ai_message *messages, size_t count,
							  tau_err *err);
const tau_err *tau_agent_error(const tau_agent *agent);
const tau_agent_config *tau_agent_config_get(const tau_agent *agent);

/* Emit a tool_execution_update event for the currently running call. */
void tau_agent_tool_update(tau_agent *agent, const tau_agent_tool_call *call, const char *text,
						   size_t len);

#endif
