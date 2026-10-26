#include "coding/compaction.h"

#include "platform/time.h"

#include "yyjson.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TOOL_RESULT_MAX_CHARS 2000

static char *dup_cstr(const char *text, tau_err *err) {
	char *copy;
	size_t len;

	if (text == NULL) {
		return NULL;
	}
	len = strlen(text);
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "compaction", "out of memory copying string");
		return NULL;
	}
	memcpy(copy, text, len + 1);
	return copy;
}

static size_t estimate_content(const tau_ai_content *content) {
	size_t chars = 0;
	size_t i;

	switch (content->type) {
	case TAU_AI_CONTENT_TEXT:
	case TAU_AI_CONTENT_THINKING:
		chars += content->text_len;
		break;
	case TAU_AI_CONTENT_IMAGE:
		chars += 4800;
		break;
	case TAU_AI_CONTENT_TOOL_CALL:
		chars += content->tool_name != NULL ? strlen(content->tool_name) : 0;
		chars += content->arguments_json != NULL ? strlen(content->arguments_json) : 0;
		break;
	case TAU_AI_CONTENT_TOOL_RESULT:
		chars += content->text_len;
		for (i = 0; i < content->part_len; i++) {
			chars += estimate_content(&content->parts[i]);
		}
		break;
	default:
		break;
	}
	return chars;
}

size_t tau_compaction_estimate_tokens(const tau_ai_message *messages, size_t len) {
	size_t chars = 0;
	size_t i;
	size_t j;

	if (messages == NULL) {
		return 0;
	}
	for (i = 0; i < len; i++) {
		for (j = 0; j < messages[i].content_len; j++) {
			chars += estimate_content(&messages[i].content[j]);
		}
	}
	return (chars + 3) / 4;
}

void tau_compaction_plan_init(tau_compaction_plan *plan) {
	if (plan != NULL) {
		memset(plan, 0, sizeof(*plan));
	}
}

void tau_compaction_plan_free(tau_compaction_plan *plan) {
	size_t i;

	if (plan == NULL) {
		return;
	}
	if (plan->messages != NULL) {
		for (i = 0; i < plan->message_count; i++) {
			tau_ai_message_free(&plan->messages[i]);
		}
	}
	free(plan->messages);
	free(plan->first_kept_entry_id);
	free(plan->previous_summary);
	memset(plan, 0, sizeof(*plan));
}

bool tau_compaction_should_compact(size_t context_tokens, size_t context_window,
								   const tau_settings *settings) {
	if (settings == NULL || !settings->compaction_enabled || context_window == 0) {
		return false;
	}
	if (context_tokens >= context_window) {
		return true;
	}
	return settings->compaction_reserve_tokens > context_window - context_tokens;
}

int tau_compaction_plan_session(const tau_session *session, size_t keep_recent_tokens,
								tau_compaction_plan *out, tau_err *err) {
	size_t *path = NULL;
	tau_ai_message *active = NULL;
	size_t active_len = 0;
	size_t depth = 0;
	size_t latest_compaction = SIZE_MAX;
	size_t start = 0;
	size_t cut = 0;
	size_t accumulated = 0;
	size_t i;
	size_t j;
	char *previous_summary = NULL;
	char *first_kept = NULL;
	tau_ai_message *messages = NULL;
	size_t message_count = 0;
	size_t message_index = 0;
	int rc;

	if (session == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "compaction", "null session or output");
		return TAU_ERR_INVALID;
	}
	tau_compaction_plan_init(out);
	rc = tau_session_branch_indices(session, &path, &depth, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (depth == 0) {
		free(path);
		return TAU_OK;
	}
	rc = tau_session_active_messages(session, &active, &active_len, err);
	if (rc != TAU_OK) {
		free(path);
		return rc;
	}
	for (i = 0; i < depth; i++) {
		tau_session_entry_view view;

		if (tau_session_entry_at(session, path[i], &view) != TAU_OK) {
			continue;
		}
		if (view.type != NULL && strcmp(view.type, "compaction") == 0) {
			latest_compaction = i;
		}
	}
	if (latest_compaction != SIZE_MAX) {
		tau_session_entry_view view;

		if (tau_session_entry_at(session, path[latest_compaction], &view) == TAU_OK) {
			previous_summary = dup_cstr(view.summary, err);
			if (view.summary != NULL && previous_summary == NULL) {
				rc = err != NULL ? err->code : TAU_ERR_NOMEM;
				goto done;
			}
			start = latest_compaction + 1;
			if (view.first_kept_entry_id != NULL) {
				for (i = 0; i < latest_compaction; i++) {
					tau_session_entry_view kept;

					if (tau_session_entry_at(session, path[i], &kept) == TAU_OK &&
						kept.id != NULL && strcmp(kept.id, view.first_kept_entry_id) == 0) {
						start = i;
						break;
					}
				}
			}
		}
	}
	cut = start;
	for (i = depth; i > start; i--) {
		tau_session_entry_view view;

		if (tau_session_entry_at(session, path[i - 1], &view) != TAU_OK ||
			view.message == NULL) {
			continue;
		}
		accumulated += tau_compaction_estimate_tokens(view.message, 1);
		if (accumulated < keep_recent_tokens) {
			continue;
		}
		for (j = i; j > start; j--) {
			tau_session_entry_view candidate;

			if (tau_session_entry_at(session, path[j - 1], &candidate) == TAU_OK &&
				candidate.message != NULL &&
				candidate.message->role == TAU_AI_ROLE_USER) {
				cut = j - 1;
				break;
			}
		}
		break;
	}
	if (cut <= start) {
		rc = TAU_OK;
		goto done;
	}
	{
		tau_session_entry_view kept;

		if (tau_session_entry_at(session, path[cut], &kept) != TAU_OK || kept.id == NULL) {
			rc = TAU_ERR_STATE;
			tau_err_set(err, rc, "compaction", "invalid cut point");
			goto done;
		}
		first_kept = dup_cstr(kept.id, err);
		if (first_kept == NULL) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			goto done;
		}
	}
	for (i = start; i < cut; i++) {
		tau_session_entry_view view;

		if (tau_session_entry_at(session, path[i], &view) == TAU_OK && view.message != NULL) {
			message_count++;
		}
	}
	if (message_count == 0) {
		rc = TAU_OK;
		goto done;
	}
	messages = (tau_ai_message *)calloc(message_count, sizeof(*messages));
	if (messages == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "compaction", "out of memory copying messages");
		rc = TAU_ERR_NOMEM;
		goto done;
	}
	for (i = start; i < cut; i++) {
		tau_session_entry_view view;

		if (tau_session_entry_at(session, path[i], &view) != TAU_OK || view.message == NULL) {
			continue;
		}
		rc = tau_ai_message_copy(&messages[message_index], view.message, err);
		if (rc != TAU_OK) {
			goto done;
		}
		message_index++;
	}
	out->valid = true;
	out->first_kept_entry_id = first_kept;
	out->previous_summary = previous_summary;
	out->messages = messages;
	out->message_count = message_count;
	out->tokens_before = tau_compaction_estimate_tokens(active, active_len);
	first_kept = NULL;
	previous_summary = NULL;
	messages = NULL;
	rc = TAU_OK;

done:
	if (messages != NULL) {
		for (i = 0; i < message_count; i++) {
			tau_ai_message_free(&messages[i]);
		}
	}
	free(messages);
	free(first_kept);
	free(previous_summary);
	tau_session_active_messages_free(active, active_len);
	free(path);
	return rc;
}

static int append_content_text(const tau_ai_content *content, tau_str *out, tau_err *err) {
	size_t i;
	int rc = TAU_OK;

	switch (content->type) {
	case TAU_AI_CONTENT_TEXT:
		if (content->text_len != 0) {
			rc = tau_str_append(out, content->text, content->text_len, err);
		}
		break;
	case TAU_AI_CONTENT_IMAGE:
		rc = tau_str_append_cstr(out, "[image]", err);
		break;
	case TAU_AI_CONTENT_TOOL_RESULT:
		if (content->text_len != 0) {
			rc = tau_str_append(out, content->text, content->text_len, err);
		}
		for (i = 0; rc == TAU_OK && i < content->part_len; i++) {
			rc = append_content_text(&content->parts[i], out, err);
		}
		break;
	default:
		break;
	}
	return rc;
}

static int append_truncated(const char *text, size_t len, tau_str *out, tau_err *err) {
	int rc;

	if (len <= TOOL_RESULT_MAX_CHARS) {
		return tau_str_append(out, text, len, err);
	}
	rc = tau_str_append(out, text, TOOL_RESULT_MAX_CHARS, err);
	if (rc == TAU_OK) {
		rc = tau_str_appendf(out, err, "\n\n[... %lu more characters truncated]",
							 (unsigned long)(len - TOOL_RESULT_MAX_CHARS));
	}
	return rc;
}

static int serialize_message(const tau_ai_message *message, tau_str *out, tau_err *err) {
	tau_str text;
	tau_str calls;
	size_t i;
	int rc = TAU_OK;

	tau_str_init(&text);
	tau_str_init(&calls);
	for (i = 0; i < message->content_len; i++) {
		const tau_ai_content *content = &message->content[i];

		if (content->type == TAU_AI_CONTENT_TOOL_CALL) {
			if (calls.len != 0) {
				rc = tau_str_append_cstr(&calls, "; ", err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(&calls,
										 content->tool_name != NULL ? content->tool_name : "tool",
										 err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(&calls, "(", err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(&calls,
										 content->arguments_json != NULL ? content->arguments_json : "{}",
										 err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(&calls, ")", err);
			}
		} else {
			rc = append_content_text(content, &text, err);
		}
		if (rc != TAU_OK) {
			goto done;
		}
	}
	if (message->role == TAU_AI_ROLE_USER && text.len != 0) {
		rc = tau_str_append_cstr(out, "[User]: ", err);
		if (rc == TAU_OK) {
			rc = tau_str_append(out, text.data, text.len, err);
		}
	} else if (message->role == TAU_AI_ROLE_ASSISTANT) {
		if (text.len != 0) {
			rc = tau_str_append_cstr(out, "[Assistant]: ", err);
			if (rc == TAU_OK) {
				rc = tau_str_append(out, text.data, text.len, err);
			}
		}
		if (rc == TAU_OK && calls.len != 0) {
			if (text.len != 0) {
				rc = tau_str_append_cstr(out, "\n\n", err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(out, "[Assistant tool calls]: ", err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append(out, calls.data, calls.len, err);
			}
		}
	} else if (message->role == TAU_AI_ROLE_TOOL_RESULT && text.len != 0) {
		rc = tau_str_append_cstr(out, "[Tool result]: ", err);
		if (rc == TAU_OK) {
			rc = append_truncated(text.data, text.len, out, err);
		}
	}
	if (rc == TAU_OK && out->len != 0) {
		rc = tau_str_append_cstr(out, "\n\n", err);
	}

done:
	tau_str_free(&text);
	tau_str_free(&calls);
	return rc;
}

static const char SUMMARIZATION_SYSTEM_PROMPT[] =
	"You are a context summarization assistant. Your task is to read a conversation "
	"between a user and an AI assistant, then produce a structured summary following "
	"the exact format specified.\n\n"
	"Do NOT continue the conversation. Do NOT respond to any questions in the "
	"conversation. ONLY output the structured summary.";

static const char SUMMARIZATION_PROMPT[] =
	"The messages above are a conversation to summarize. Create a structured context "
	"checkpoint summary that another LLM will use to continue the work.\n\n"
	"Use this EXACT format:\n\n"
	"## Goal\n"
	"[What is the user trying to accomplish? Can be multiple items if the session "
	"covers different tasks.]\n\n"
	"## Constraints & Preferences\n"
	"- [Any constraints, preferences, or requirements mentioned by user]\n"
	"- [Or \"(none)\" if none were mentioned]\n\n"
	"## Progress\n"
	"### Done\n"
	"- [x] [Completed tasks/changes]\n\n"
	"### In Progress\n"
	"- [ ] [Current work]\n\n"
	"### Blocked\n"
	"- [Issues preventing progress, if any]\n\n"
	"## Key Decisions\n"
	"- **[Decision]**: [Brief rationale]\n\n"
	"## Next Steps\n"
	"1. [Ordered list of what should happen next]\n\n"
	"## Critical Context\n"
	"- [Any data, examples, or references needed to continue]\n"
	"- [Or \"(none)\" if not applicable]\n\n"
	"Keep each section concise. Preserve exact file paths, function names, and error "
	"messages.";

static const char UPDATE_SUMMARIZATION_PROMPT[] =
	"The messages above are NEW conversation messages to incorporate into the existing "
	"summary provided in <previous-summary> tags.\n\n"
	"Update the existing structured summary with new information. RULES:\n"
	"- PRESERVE all existing information from the previous summary\n"
	"- ADD new progress, decisions, and context from the new messages\n"
	"- UPDATE the Progress section: move items from \"In Progress\" to \"Done\" when "
	"completed\n"
	"- UPDATE \"Next Steps\" based on what was accomplished\n"
	"- PRESERVE exact file paths, function names, and error messages\n"
	"- If something is no longer relevant, you may remove it\n\n"
	"Use this EXACT format:\n\n"
	"## Goal\n"
	"[Preserve existing goals, add new ones if the task expanded]\n\n"
	"## Constraints & Preferences\n"
	"- [Preserve existing, add new ones discovered]\n\n"
	"## Progress\n"
	"### Done\n"
	"- [x] [Include previously done items AND newly completed items]\n\n"
	"### In Progress\n"
	"- [ ] [Current work - update based on progress]\n\n"
	"### Blocked\n"
	"- [Current blockers - remove if resolved]\n\n"
	"## Key Decisions\n"
	"- **[Decision]**: [Brief rationale] (preserve all previous, add new)\n\n"
	"## Next Steps\n"
	"1. [Update based on current state]\n\n"
	"## Critical Context\n"
	"- [Preserve important context, add new if needed]\n\n"
	"Keep each section concise. Preserve exact file paths, function names, and error "
	"messages.";

typedef struct {
	tau_str *text;
	tau_ai_usage usage;
	tau_ai_stop_reason stop;
	bool failed;
	bool tool_call;
	char error[512];
} summarize_state;

static void summarize_append(summarize_state *state, const char *data, size_t len) {
	if (data == NULL || len == 0) {
		return;
	}
	if (tau_str_append(state->text, data, len, NULL) != TAU_OK) {
		state->failed = true;
		snprintf(state->error, sizeof(state->error), "out of memory collecting summary");
	}
}

static void summarize_callback(const tau_ai_event *event, void *ctx) {
	summarize_state *state = (summarize_state *)ctx;

	if (event == NULL || state == NULL) {
		return;
	}
	switch (event->type) {
	case TAU_AI_EVENT_TEXT_DELTA:
		summarize_append(state, event->delta, event->delta_len);
		break;
	case TAU_AI_EVENT_TEXT_END:
		if (state->text->len == 0) {
			summarize_append(state, event->text, event->text_len);
		}
		break;
	case TAU_AI_EVENT_TOOLCALL_START:
	case TAU_AI_EVENT_TOOLCALL_DELTA:
	case TAU_AI_EVENT_TOOLCALL_END:
		state->tool_call = true;
		break;
	case TAU_AI_EVENT_DONE:
		if (event->message != NULL) {
			state->usage = event->message->usage;
			state->stop = event->message->stop_reason;
			if (state->text->len == 0) {
				size_t i;

				for (i = 0; i < event->message->content_len; i++) {
					const tau_ai_content *content = &event->message->content[i];

					if (content->type == TAU_AI_CONTENT_TEXT && content->text_len != 0) {
						summarize_append(state, content->text, content->text_len);
					} else if (content->type == TAU_AI_CONTENT_TOOL_CALL) {
						state->tool_call = true;
					}
				}
			}
		}
		break;
	case TAU_AI_EVENT_ERROR:
		state->failed = true;
		state->stop = TAU_AI_STOP_ERROR;
		if (event->error != NULL) {
			snprintf(state->error, sizeof(state->error), "%s", event->error->message);
		} else {
			snprintf(state->error, sizeof(state->error), "provider stream failed");
		}
		break;
	default:
		break;
	}
}

int tau_compaction_summarize(const tau_ai_provider *provider, const char *base_url,
							 const char *api_key, const char *provider_id,
							 const char *model_id, const tau_ai_message *messages,
							 size_t message_len, const char *thinking_level,
							 const char *previous_summary,
							 const char *custom_instructions, tau_str *summary,
							 tau_ai_usage *usage, tau_err *err) {
	tau_str conversation;
	tau_str prompt;
	tau_ai_message request_message;
	tau_ai_request request;
	summarize_state state;
	size_t i;
	int rc;

	if (provider == NULL || provider_id == NULL || model_id == NULL || summary == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "compaction", "invalid summarization request");
		return TAU_ERR_INVALID;
	}
	tau_str_clear(summary);
	tau_str_init(&conversation);
	tau_str_init(&prompt);
	memset(&request_message, 0, sizeof(request_message));
	memset(&state, 0, sizeof(state));
	state.text = summary;
	state.stop = TAU_AI_STOP_STOP;
	for (i = 0; i < message_len; i++) {
		rc = serialize_message(&messages[i], &conversation, err);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	rc = tau_str_append_cstr(&prompt, "<conversation>\n", err);
	if (rc == TAU_OK) {
		rc = tau_str_append(&prompt, conversation.data, conversation.len, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&prompt, "\n</conversation>\n\n", err);
	}
	if (rc == TAU_OK && previous_summary != NULL && previous_summary[0] != '\0') {
		rc = tau_str_append_cstr(&prompt, "<previous-summary>\n", err);
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(&prompt, previous_summary, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(&prompt, "\n</previous-summary>\n\n", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&prompt,
								 previous_summary != NULL && previous_summary[0] != '\0'
									 ? UPDATE_SUMMARIZATION_PROMPT
									 : SUMMARIZATION_PROMPT,
								 err);
	}
	if (rc == TAU_OK && custom_instructions != NULL && custom_instructions[0] != '\0') {
		rc = tau_str_append_cstr(&prompt, "\n\nAdditional focus: ", err);
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(&prompt, custom_instructions, err);
		}
	}
	if (rc != TAU_OK) {
		goto done;
	}
	tau_ai_message_init(&request_message, TAU_AI_ROLE_USER, (int64_t)tau_wall_ms());
	{
		tau_ai_content *content = tau_ai_message_add(&request_message, TAU_AI_CONTENT_TEXT, err);

		if (content == NULL) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			goto done;
		}
		rc = tau_ai_content_set_text(content, prompt.data, prompt.len, err);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	memset(&request, 0, sizeof(request));
	request.provider = provider_id;
	request.model = model_id;
	request.messages = &request_message;
	request.message_len = 1;
	request.system_prompt = SUMMARIZATION_SYSTEM_PROMPT;
	request.api_key = api_key;
	request.max_tokens = 4096;
	request.thinking_level = thinking_level;
	request.timeout_ms = 120000;
	request.max_retries = 2;
	request.max_retry_delay_ms = 1000;
	rc = tau_ai_provider_stream(provider, &request, base_url, summarize_callback, &state, err);
	if (rc != TAU_OK) {
		goto done;
	}
	if (state.failed) {
		tau_err_set(err, TAU_ERR_PROVIDER, "compaction", "%s",
					state.error[0] != '\0' ? state.error : "summarization failed");
		rc = TAU_ERR_PROVIDER;
		goto done;
	}
	if (state.tool_call) {
		tau_err_set(err, TAU_ERR_PROVIDER, "compaction",
					"summarization attempted to call a tool");
		rc = TAU_ERR_PROVIDER;
		goto done;
	}
	if (state.stop == TAU_AI_STOP_LENGTH) {
		tau_err_set(err, TAU_ERR_PROVIDER, "compaction",
					"summarization hit the token cap and is incomplete");
		rc = TAU_ERR_PROVIDER;
		goto done;
	}
	if (state.stop == TAU_AI_STOP_ERROR) {
		tau_err_set(err, TAU_ERR_PROVIDER, "compaction", "summarization failed");
		rc = TAU_ERR_PROVIDER;
		goto done;
	}
	if (state.stop == TAU_AI_STOP_ABORTED) {
		tau_err_set(err, TAU_ERR_CANCELED, "compaction", "summarization aborted");
		rc = TAU_ERR_CANCELED;
		goto done;
	}
	if (summary->len == 0) {
		tau_err_set(err, TAU_ERR_PROVIDER, "compaction", "summarization returned no text");
		rc = TAU_ERR_PROVIDER;
		goto done;
	}
	if (usage != NULL) {
		*usage = state.usage;
	}
	rc = TAU_OK;

done:
	tau_ai_message_free(&request_message);
	tau_str_free(&conversation);
	tau_str_free(&prompt);
	return rc;
}

int tau_compaction_apply(tau_session *session, const tau_compaction_plan *plan,
						 const char *summary, const tau_ai_usage *usage, char **out_id,
						 tau_err *err) {
	if (session == NULL || plan == NULL || !plan->valid || summary == NULL ||
		plan->first_kept_entry_id == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "compaction", "invalid compaction plan");
		return TAU_ERR_INVALID;
	}
	return tau_session_append_compaction(session, summary, plan->first_kept_entry_id,
										 plan->tokens_before, usage, out_id, err);
}

void tau_compaction_result_init(tau_compaction_result *result) {
	if (result != NULL) {
		memset(result, 0, sizeof(*result));
	}
}

void tau_compaction_result_free(tau_compaction_result *result) {
	if (result == NULL) {
		return;
	}
	free(result->summary);
	free(result->first_kept_entry_id);
	free(result->entry_id);
	memset(result, 0, sizeof(*result));
}

static bool result_add_str(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key,
						   const char *value) {
	return yyjson_mut_obj_add_strcpy(doc, obj, key, value != NULL ? value : "");
}

static int result_add_usage(yyjson_mut_doc *doc, yyjson_mut_val *obj,
							const tau_ai_usage *usage) {
	yyjson_mut_val *usage_obj = yyjson_mut_obj(doc);
	yyjson_mut_val *cost;

	if (usage_obj == NULL) {
		return TAU_ERR_NOMEM;
	}
	cost = yyjson_mut_obj(doc);
	if (cost == NULL) {
		return TAU_ERR_NOMEM;
	}
	if (!yyjson_mut_obj_add_uint(doc, usage_obj, "input", usage->input) ||
		!yyjson_mut_obj_add_uint(doc, usage_obj, "output", usage->output) ||
		!yyjson_mut_obj_add_uint(doc, usage_obj, "cacheRead", usage->cache_read) ||
		!yyjson_mut_obj_add_uint(doc, usage_obj, "cacheWrite", usage->cache_write) ||
		!yyjson_mut_obj_add_uint(doc, usage_obj, "totalTokens",
								 usage->input + usage->output) ||
		!yyjson_mut_obj_add_real(doc, cost, "input", usage->cost_input) ||
		!yyjson_mut_obj_add_real(doc, cost, "output", usage->cost_output) ||
		!yyjson_mut_obj_add_real(doc, cost, "cacheRead", usage->cost_cache_read) ||
		!yyjson_mut_obj_add_real(doc, cost, "cacheWrite", usage->cost_cache_write) ||
		!yyjson_mut_obj_add_real(doc, cost, "total", usage->cost_total) ||
		!yyjson_mut_obj_add_val(doc, usage_obj, "cost", cost) ||
		!yyjson_mut_obj_add_val(doc, obj, "usage", usage_obj)) {
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

int tau_compaction_result_to_json(const tau_compaction_result *result, tau_str *out,
								  tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	char *json;
	int rc;

	if (result == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "compaction", "null compaction result");
		return TAU_ERR_INVALID;
	}
	tau_str_clear(out);
	doc = yyjson_mut_doc_new(NULL);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "compaction", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	if (root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "compaction", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	rc = TAU_OK;
	if (!result_add_str(doc, root, "summary", result->summary) ||
		!result_add_str(doc, root, "firstKeptEntryId", result->first_kept_entry_id) ||
		!yyjson_mut_obj_add_uint(doc, root, "tokensBefore", result->tokens_before) ||
		!yyjson_mut_obj_add_uint(doc, root, "estimatedTokensAfter",
								 (uint64_t)result->estimated_tokens_after)) {
		rc = TAU_ERR_NOMEM;
	} else {
		rc = result_add_usage(doc, root, &result->usage);
	}
	if (rc == TAU_OK) {
		json = yyjson_mut_write(doc, 0, NULL);
		if (json == NULL) {
			rc = TAU_ERR_NOMEM;
		} else {
			rc = tau_str_set(out, json, strlen(json), err);
			free(json);
		}
	}
	yyjson_mut_doc_free(doc);
	if (rc == TAU_ERR_NOMEM) {
		tau_err_set(err, rc, "compaction", "out of memory building JSON");
	}
	return rc;
}

static size_t session_active_tokens(const tau_session *session) {
	tau_ai_message *messages = NULL;
	size_t message_len = 0;
	tau_err err;
	size_t tokens = 0;

	tau_err_clear(&err);
	if (tau_session_active_messages(session, &messages, &message_len, &err) == TAU_OK) {
		tokens = tau_compaction_estimate_tokens(messages, message_len);
	}
	tau_session_active_messages_free(messages, message_len);
	return tokens;
}

int tau_compaction_run(tau_session *session, const tau_compaction_options *options,
					   tau_compaction_result *result, tau_err *err) {
	tau_compaction_plan plan;
	tau_str summary;
	tau_ai_usage usage;
	char *entry_id = NULL;
	int rc;

	if (session == NULL || options == NULL || options->provider == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "compaction", "invalid compaction run");
		return TAU_ERR_INVALID;
	}
	if (result != NULL) {
		tau_compaction_result_init(result);
	}
	tau_compaction_plan_init(&plan);
	tau_str_init(&summary);
	memset(&usage, 0, sizeof(usage));
	rc = tau_compaction_plan_session(session, options->keep_recent_tokens, &plan, err);
	if (rc != TAU_OK) {
		goto done;
	}
	if (!plan.valid) {
		if (options->require_plan) {
			tau_err_set(err, TAU_ERR_STATE, "compaction",
						"Nothing to compact (session too small or already compacted)");
			rc = TAU_ERR_STATE;
		}
		goto done;
	}
	rc = tau_compaction_summarize(options->provider, options->base_url, options->api_key,
								  options->provider_id, options->model_id, plan.messages,
								  plan.message_count, options->thinking_level,
								  plan.previous_summary, options->custom_instructions,
								  &summary, &usage, err);
	if (rc == TAU_OK) {
		rc = tau_compaction_apply(session, &plan, summary.data, &usage, &entry_id, err);
	}
	if (rc == TAU_OK && result != NULL) {
		result->applied = true;
		result->summary = dup_cstr(summary.data, err);
		result->first_kept_entry_id = dup_cstr(plan.first_kept_entry_id, err);
		result->entry_id = entry_id;
		entry_id = NULL;
		result->tokens_before = (uint64_t)plan.tokens_before;
		result->estimated_tokens_after = session_active_tokens(session);
		result->usage = usage;
		if (result->summary == NULL || result->first_kept_entry_id == NULL) {
			if (err != NULL && err->code == TAU_OK) {
				tau_err_set(err, TAU_ERR_NOMEM, "compaction",
							"out of memory copying compaction result");
			}
			rc = err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
		}
	}
done:
	free(entry_id);
	tau_str_free(&summary);
	tau_compaction_plan_free(&plan);
	return rc;
}
