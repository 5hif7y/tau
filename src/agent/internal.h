#ifndef TAU_AGENT_INTERNAL_H
#define TAU_AGENT_INTERNAL_H

#include "agent/agent.h"
#include "core/vec.h"

struct tau_agent {
	tau_agent_config config;
	char *base_url;
	char *api_key;
	char *model;
	char *system_prompt;
	char *thinking_level;
	tau_agent_tool *tools;
	char **tool_storage;
	size_t tool_len;
	tau_ai_tool *declarations;
	size_t declaration_len;
	tau_vec messages;
	tau_vec context;
	tau_vec steering;
	tau_vec follow_up;
	tau_err error;
	bool context_active;
	bool streaming;
	bool aborted;
};

tau_ai_message *tau_agent__push_message(tau_agent *agent, tau_ai_message *message, tau_err *err);
int tau_agent__set_tools(tau_agent *agent, const tau_agent_tool *tools, size_t tool_len,
						 tau_err *err);
int tau_agent__replace_context(tau_agent *agent, const tau_ai_message *messages, size_t len,
							   tau_err *err);
int tau_agent__loop(tau_agent *agent, const tau_ai_message *prompts, size_t prompt_len,
					bool skip_initial_steering, tau_err *err);
int tau_agent__take_queue(tau_agent *agent, tau_vec *queue, tau_agent_queue_mode mode,
						  tau_vec *out, tau_err *err);
void tau_agent__free_messages(tau_vec *messages);
void tau_agent__emit(tau_agent *agent, const tau_agent_event *event);
void tau_agent__set_error(tau_agent *agent, const tau_err *err);

#endif
