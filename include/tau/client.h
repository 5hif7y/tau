#ifndef TAU_CLIENT_H
#define TAU_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Stable embedded C API.
 *
 * The client owns a session, an agent, the built-in coding tools, and (for the
 * faux provider) the deterministic provider state. Config strings are copied
 * during tau_client_new(). The event callback and event_ctx are stored and must
 * remain valid until tau_client_free(). Event JSON strings passed to the
 * callback are valid only for the duration of that callback.
 */

typedef enum {
	TAU_STATUS_OK = 0,
	TAU_STATUS_INVALID = 1,
	TAU_STATUS_NOMEM,
	TAU_STATUS_IO,
	TAU_STATUS_JSON,
	TAU_STATUS_UTF8,
	TAU_STATUS_PARSE,
	TAU_STATUS_STATE,
	TAU_STATUS_PROVIDER,
	TAU_STATUS_CANCELED,
	TAU_STATUS_TIMEOUT,
	TAU_STATUS_AGAIN,
	TAU_STATUS_UNSUPPORTED
} tau_status;

typedef struct {
	tau_status code;
	char message[512];
} tau_error;

typedef struct tau_client tau_client;

typedef enum {
	TAU_CLIENT_ROLE_SYSTEM = 0,
	TAU_CLIENT_ROLE_USER,
	TAU_CLIENT_ROLE_ASSISTANT,
	TAU_CLIENT_ROLE_TOOL_RESULT,
	TAU_CLIENT_ROLE_UNKNOWN
} tau_client_role;

/*
 * Image input for prompt/steer/follow-up calls. data is copied during the call
 * and may be freed by the caller afterwards. mime_type is a MIME type such as
 * "image/png" or "image/jpeg".
 */
typedef struct {
	const char *mime_type;
	const void *data;
	size_t data_len;
} tau_client_image;

/* Borrowed image view returned by tau_client_message_image_at(). */
typedef struct {
	const char *mime_type;
	const void *data;
	size_t data_len;
} tau_client_image_view;

/*
 * Read-only view of one message in the client's agent transcript.
 *
 * text is borrowed from the client and is valid until the next
 * tau_client_message_at() call, the next prompt/queue operation, or
 * tau_client_free(). It concatenates the message's text and tool-result text
 * blocks; tool-call arguments are not included. image_count is the number of
 * image blocks, including images inside tool-result parts. Use
 * tau_client_message_image_at() to read them.
 */
typedef struct {
	tau_client_role role;
	int64_t timestamp_ms;
	size_t content_count;
	size_t image_count;
	const char *text;
	size_t text_len;
} tau_client_message;

typedef struct {
	/* Event type name, for example "message_end" or "tool_execution_start". */
	const char *type;
	/* Compact JSON object for the event; borrowed for this callback only. */
	const char *json;
} tau_client_event;

typedef void (*tau_client_event_cb)(const tau_client_event *event, void *ctx);

/* One tool call returned by a custom provider. Strings are borrowed. */
typedef struct {
	const char *id;
	const char *name;
	const char *arguments_json;
} tau_client_tool_call;

/*
 * Optional text-delta emitter. The client sets emit_text/emit_ctx before
 * invoking the provider callback. The provider may call emit_text one or more
 * times before returning to stream text; return 0 on success and nonzero to
 * cancel. The final response.text may repeat the streamed text.
 */
typedef int (*tau_client_provider_emit_fn)(void *userdata, const char *text, size_t len,
										   tau_error *error);

/*
 * Complete assistant response returned by a custom provider. All pointers are
 * borrowed for the duration of the provider callback; the client copies what it
 * needs. tool_calls may be NULL when tool_call_count is zero. stop_reason is
 * "stop", "tool_use"/"tool_call", "length" or "error"; NULL infers "tool_use"
 * when tool_call_count is nonzero and "stop" otherwise.
 */
typedef struct {
	const char *text;
	const tau_client_tool_call *tool_calls;
	size_t tool_call_count;
	const char *stop_reason;
	const char *error_message;
	uint64_t input_tokens;
	uint64_t output_tokens;
	uint64_t cache_read_tokens;
	uint64_t cache_write_tokens;
	double cost_total;
	/* Set by the client; providers may call these to stream text deltas. */
	tau_client_provider_emit_fn emit_text;
	void *emit_ctx;
} tau_client_provider_response;

/*
 * Custom provider callback. request_json is a compact JSON object containing
 * provider, model, systemPrompt, messages, tools, maxTokens, temperature,
 * thinkingLevel, baseUrl and apiKey as applicable. Return 0 on success and fill
 * response; return nonzero on failure and fill error (error may be NULL). The
 * client sets response->emit_text/emit_ctx before the call; invoke emit_text to
 * stream text deltas, or leave it unused to return response->text at once.
 *
 * The callback runs synchronously inside tau_client_prompt(). It may call
 * tau_client_abort() to cancel the prompt, but must not call prompt/queue
 * methods recursively.
 */
typedef int (*tau_client_provider_fn)(void *userdata, const char *request_json,
									  tau_client_provider_response *response,
									  tau_error *error);

typedef struct {
	/*
	 * Model identifier in pi's "provider/id[:thinking]" form. Required.
	 * Examples: "faux/faux", "anthropic/claude-sonnet-4-5",
	 * "openai/gpt-4o". A catalog model supplies its API and base URL.
	 */
	const char *model;
	/* Optional explicit key. When NULL, the normal auth file/env lookup runs. */
	const char *api_key;
	/* Optional base URL override. */
	const char *base_url;
	/* Working directory for tools and the session. Defaults to the process cwd. */
	const char *cwd;
	/* Optional custom system prompt. NULL builds the default coding prompt. */
	const char *system_prompt;
	/* Optional session JSONL path. NULL keeps the session in memory. An existing
	 * session must have the same cwd as the client. */
	const char *session_path;
	/* Optional comma-separated allow/deny tool lists and no-tools switch. */
	const char *tools;
	const char *exclude_tools;
	bool no_tools;
	/* Optional thinking level; falls back to the model spec suffix. */
	const char *thinking_level;
	uint32_t max_tokens;
	uint32_t timeout_ms;
	unsigned max_retries;
	uint32_t max_retry_delay_ms;
	/* Deterministic response used by the faux provider. */
	const char *faux_text;
	/*
	 * Optional custom provider. When set, it replaces the built-in provider
	 * lookup for config->model. The provider/id portion of config->model is
	 * still used for session metadata. Images are normalized with the default
	 * limits because no catalog model supplies per-model limits.
	 */
	tau_client_provider_fn provider_fn;
	void *provider_ctx;
	/* Optional event observer. May be NULL. */
	tau_client_event_cb on_event;
	void *event_ctx;
	/*
	 * Optional explicit MCP configuration file. The embedded API never loads
	 * user/project settings implicitly; set this to opt into MCP servers.
	 */
	const char *mcp_config_path;
} tau_client_config;

/*
 * Create a client. On failure returns NULL and fills error. error may be NULL.
 * The default model is not implicit: config->model must be set.
 */
tau_client *tau_client_new(const tau_client_config *config, tau_error *error);
void tau_client_free(tau_client *client);

/*
 * Run one prompt to completion. The response is the concatenation of the final
 * assistant text blocks, available through tau_client_last_text(). Messages
 * are persisted to the session when one is configured. On failure returns a
 * non-OK status and fills error.
 */
tau_status tau_client_prompt(tau_client *client, const char *text, tau_error *error);

/*
 * Run one prompt with attached images. text may be NULL or empty when at least
 * one image is supplied. Images are normalized to the model's inline limits
 * before they enter the transcript; images that cannot be processed are
 * omitted and a hint is appended to the user text.
 */
tau_status tau_client_prompt_images(tau_client *client, const char *text,
									const tau_client_image *images, size_t image_count,
									tau_error *error);

/* Request cooperative cancellation. Safe from an event callback. */
void tau_client_abort(tau_client *client);

/*
 * Queue a user message for the current or next turn. Safe from an event
 * callback, which is the intended way to steer a synchronous prompt. The
 * message is copied. Steering is delivered before the next provider call;
 * follow-up is delivered after steering and after the current turn completes.
 */
tau_status tau_client_steer(tau_client *client, const char *text, tau_error *error);
tau_status tau_client_follow_up(tau_client *client, const char *text, tau_error *error);
tau_status tau_client_steer_images(tau_client *client, const char *text,
								   const tau_client_image *images, size_t image_count,
								   tau_error *error);
tau_status tau_client_follow_up_images(tau_client *client, const char *text,
									   const tau_client_image *images, size_t image_count,
									   tau_error *error);

/* Drop pending steering and follow-up messages. Safe from an event callback. */
void tau_client_clear_queues(tau_client *client);

/* Last prompt's final assistant text. Never NULL; empty before the first prompt. */
const char *tau_client_last_text(const tau_client *client);

size_t tau_client_message_count(const tau_client *client);

/*
 * Fill out with a borrowed view of message index. Returns TAU_STATUS_INVALID
 * for a NULL client/out or an out-of-range index. text is never NULL; it is an
 * empty string when the message has no text or tool-result text blocks.
 */
tau_status tau_client_message_at(tau_client *client, size_t index, tau_client_message *out,
								 tau_error *error);

/*
 * Fill out with a borrowed view of image image_index in message index. The
 * pointers remain valid until the next prompt/queue operation, the next
 * message_at/message_image_at call, or tau_client_free().
 */
tau_status tau_client_message_image_at(tau_client *client, size_t index, size_t image_index,
									  tau_client_image_view *out, tau_error *error);

/* Borrowed session id; never NULL for a valid client. */
const char *tau_client_session_id(const tau_client *client);
/* Borrowed session path; NULL for in-memory sessions. */
const char *tau_client_session_path(const tau_client *client);

#ifdef __cplusplus
}
#endif

#endif
