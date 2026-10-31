#ifndef TAU_AGENT_TYPES_H
#define TAU_AGENT_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ai/provider.h"
#include "ai/types.h"
#include "core/str.h"

typedef struct tau_agent tau_agent;

/*
 * PARALLEL follows pi's scheduling order: all tool calls are started and
 * prepared first, immediate results end during preparation, and prepared calls
 * end before results are appended in call order. Tool callbacks are synchronous
 * in this C API, so their bodies still execute one at a time.
 */
typedef enum {
	TAU_AGENT_TOOL_SEQUENTIAL,
	TAU_AGENT_TOOL_PARALLEL
} tau_agent_tool_mode;

/*
 * Per-tool override. INHERIT follows the agent's tool_mode; SEQUENTIAL forces
 * the whole batch to run sequentially, matching pi's executionMode.
 */
typedef enum {
	TAU_AGENT_TOOL_EXEC_INHERIT,
	TAU_AGENT_TOOL_EXEC_SEQUENTIAL,
	TAU_AGENT_TOOL_EXEC_PARALLEL
} tau_agent_tool_execution_mode;

/* Default (zero-initialized) queue mode is one-at-a-time, matching pi. */
typedef enum {
	TAU_AGENT_QUEUE_ONE_AT_A_TIME,
	TAU_AGENT_QUEUE_ALL
} tau_agent_queue_mode;

typedef enum {
	TAU_AGENT_TURN_DEFAULT,
	TAU_AGENT_TURN_CONTINUE,
	TAU_AGENT_TURN_END
} tau_agent_turn_action;

typedef struct tau_agent_tool_call {
	const char *id;
	const char *name;
	const char *arguments_json;
	size_t content_index;
} tau_agent_tool_call;

typedef struct tau_agent_tool_result {
	char *text;
	size_t text_len;
	char *details_json;
	/* Optional structured parts. When non-empty they replace text for the LLM. */
	tau_ai_content *parts;
	size_t part_len;
	size_t part_cap;
	tau_ai_usage usage;
	bool is_error;
	bool terminate;
	uint64_t duration_ms;
} tau_agent_tool_result;

/*
 * Optional argument normalization before schema validation, equivalent to
 * pi's prepareArguments. The callback appends the prepared JSON to out and
 * receives the tool userdata. An empty out means "use the original arguments".
 */
typedef int (*tau_agent_prepare_arguments_fn)(const char *arguments_json, tau_str *out,
											  void *userdata, tau_err *err);

/*
 * Asynchronous tool execution. The agent owns result and job for the duration
 * of the call. start() may fill result and call tau_agent_tool_job_complete()
 * before returning, or retain job and complete it from another thread. When
 * start() returns TAU_OK the agent waits until the job is completed. Returning
 * an error from start() fails the tool immediately and invalidates job.
 *
 * tau_agent_tool_job_aborted() may be polled by the worker so it can finish
 * early after tau_agent_abort(). The optional cancel() callback is invoked once
 * on the agent thread when an abort is observed while waiting.
 */
typedef struct tau_agent_tool_job tau_agent_tool_job;

typedef int (*tau_agent_tool_start_fn)(tau_agent *agent, const tau_agent_tool_call *call,
									   tau_agent_tool_result *result,
									   tau_agent_tool_job *job, void *userdata,
									   tau_err *err);
typedef void (*tau_agent_tool_cancel_fn)(tau_agent_tool_job *job, void *userdata);

typedef struct tau_agent_tool {
	const char *name;
	const char *description;
	const char *parameters_json;
	tau_agent_tool_execution_mode execution_mode;
	int (*execute)(tau_agent *agent, const tau_agent_tool_call *call,
				   tau_agent_tool_result *result, void *userdata, tau_err *err);
	void *userdata;
	tau_agent_prepare_arguments_fn prepare_arguments;
	tau_agent_tool_start_fn start;
	tau_agent_tool_cancel_fn cancel;
} tau_agent_tool;

typedef struct {
	bool block;
	bool terminate;
	const char *reason;
} tau_agent_before_tool_decision;

/*
 * The hook may replace call->arguments_json to change what execute() receives.
 * The replacement is not revalidated, matching pi; the pointer must stay valid
 * until execute() returns.
 */
typedef void (*tau_agent_before_tool_fn)(tau_agent *agent, tau_agent_tool_call *call,
										 const char *args_json,
										 tau_agent_before_tool_decision *decision,
										 void *userdata);
typedef void (*tau_agent_after_tool_fn)(tau_agent *agent, const tau_agent_tool_call *call,
										tau_agent_tool_result *result, void *userdata);
typedef tau_agent_turn_action (*tau_agent_finish_turn_fn)(
	tau_agent *agent, const tau_ai_message *assistant, const tau_ai_message *tool_results,
	size_t tool_result_len, void *userdata);

/*
 * Replacement state for the next turn. NULL fields keep the current value.
 * A non-NULL model must not be empty. For thinking_level, "" or "off" disables
 * thinking. Messages to append are copied into the transcript.
 */
typedef struct {
	const tau_ai_message *messages;
	size_t message_len;
	const char *model;
	const char *thinking_level;
	bool replace_tools;
	const tau_agent_tool *tools;
	size_t tool_len;
	bool replace_context;
	const tau_ai_message *context_messages;
	size_t context_message_len;
} tau_agent_next_turn_update;

/*
 * Called once per provider request, after the request is built from the
 * provider-visible context and before prepare_request. This is the C
 * equivalent of pi's transformContext: the hook may filter, reorder, or
 * replace request->messages for this request. Any replacement pointers must
 * remain valid until the provider stream returns. There is no convertToLlm
 * hook because the transcript already stores tau_ai_message values.
 */
typedef int (*tau_agent_transform_context_fn)(tau_agent *agent, tau_ai_request *request,
											  void *userdata, tau_err *err);

/*
 * Called immediately before every provider request, including the first,
 * after transform_context. The hook may modify the request for this call only.
 * Any replacement pointers it installs must remain valid until the provider
 * stream returns.
 */
typedef int (*tau_agent_prepare_request_fn)(tau_agent *agent, tau_ai_request *request,
											void *userdata, tau_err *err);

/*
 * Called after a completed turn when another turn will run. Messages in the
 * update are copied into the transcript and emitted with normal lifecycle
 * events. Model, thinking and tool updates persist for subsequent requests.
 * When replace_context is true, context_messages replaces the provider-visible
 * conversation while the public transcript remains append-only. Pointers are
 * borrowed only for the duration of the callback.
 */
typedef int (*tau_agent_prepare_next_turn_fn)(
	tau_agent *agent, const tau_ai_message *assistant, const tau_ai_message *tool_results,
	size_t tool_result_len, tau_agent_next_turn_update *update, void *userdata,
	tau_err *err);

/*
 * A stream function must deliver normalized provider events and return
 * TAU_OK even when the provider reports an error through an ERROR event.
 */
typedef int (*tau_agent_stream_fn)(void *userdata, const tau_ai_request *request,
								   tau_ai_event_cb on_event, void *ctx, tau_err *err);

typedef enum {
	TAU_AGENT_EVENT_START,
	TAU_AGENT_EVENT_END,
	TAU_AGENT_EVENT_TURN_START,
	TAU_AGENT_EVENT_TURN_END,
	TAU_AGENT_EVENT_MESSAGE_START,
	TAU_AGENT_EVENT_MESSAGE_UPDATE,
	TAU_AGENT_EVENT_MESSAGE_END,
	TAU_AGENT_EVENT_TOOL_EXECUTION_START,
	TAU_AGENT_EVENT_TOOL_EXECUTION_UPDATE,
	TAU_AGENT_EVENT_TOOL_EXECUTION_END
} tau_agent_event_type;

typedef struct {
	tau_agent_event_type type;
	const tau_ai_message *message;
	const tau_ai_event *ai_event;
	const tau_agent_tool_call *tool_call;
	const tau_agent_tool_result *tool_result;
	const tau_ai_message *messages;
	size_t message_len;
	const tau_ai_message *tool_results;
	size_t tool_result_len;
	bool is_error;
	uint64_t duration_ms;
} tau_agent_event;

typedef void (*tau_agent_event_cb)(const tau_agent_event *event, void *ctx);

/*
 * Strings and tool metadata are copied by tau_agent_new. The provider struct,
 * callbacks and userdata pointers are borrowed and must outlive the agent.
 */
typedef struct {
	const tau_ai_provider *provider;
	const char *base_url;
	const char *api_key;
	const char *model;
	const char *system_prompt;
	const tau_agent_tool *tools;
	size_t tool_len;
	tau_agent_tool_mode tool_mode;
	tau_agent_queue_mode steering_mode;
	tau_agent_queue_mode follow_up_mode;

	/* Optional override. When NULL, provider/base_url are used. */
	tau_agent_stream_fn stream;
	void *stream_userdata;

	uint32_t max_tokens;
	bool has_temperature;
	double temperature;
	const char *thinking_level;
	uint32_t timeout_ms;
	unsigned max_retries;
	uint32_t max_retry_delay_ms;

	tau_agent_before_tool_fn before_tool_call;
	void *before_tool_ctx;
	tau_agent_after_tool_fn after_tool_call;
	void *after_tool_ctx;
	tau_agent_finish_turn_fn finish_turn;
	void *finish_turn_ctx;
	tau_agent_transform_context_fn transform_context;
	void *transform_context_ctx;
	tau_agent_prepare_request_fn prepare_request;
	void *prepare_request_ctx;
	tau_agent_prepare_next_turn_fn prepare_next_turn;
	void *prepare_next_turn_ctx;

	tau_agent_event_cb on_event;
	void *event_ctx;
} tau_agent_config;

void tau_agent_tool_result_init(tau_agent_tool_result *result);
void tau_agent_tool_result_free(tau_agent_tool_result *result);
int tau_agent_tool_result_set_text(tau_agent_tool_result *result, const char *text, size_t len,
								   tau_err *err);
int tau_agent_tool_result_append_text(tau_agent_tool_result *result, const char *text, size_t len,
									  tau_err *err);
int tau_agent_tool_result_add_text(tau_agent_tool_result *result, const char *text, size_t len,
								   tau_err *err);
int tau_agent_tool_result_add_image(tau_agent_tool_result *result, const char *mime_type,
									const void *data, size_t len, tau_err *err);
int tau_agent_tool_result_set_details(tau_agent_tool_result *result, const char *json,
									  tau_err *err);
int tau_agent_tool_result_set_error(tau_agent_tool_result *result, const char *text, size_t len,
									tau_err *err);

/* Mark an asynchronous tool job as complete. Safe to call from any thread. */
int tau_agent_tool_job_complete(tau_agent_tool_job *job);
/* Whether an abort was observed while the agent waits for this job. */
bool tau_agent_tool_job_aborted(tau_agent_tool_job *job);

const char *tau_agent_event_type_name(tau_agent_event_type type);
const char *tau_agent_turn_action_name(tau_agent_turn_action action);

#endif
