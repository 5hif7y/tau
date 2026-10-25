#include "coding/usage.h"

#include <string.h>

static uint64_t add_tokens(uint64_t first, uint64_t second) {
	if (UINT64_MAX - first < second) {
		return UINT64_MAX;
	}
	return first + second;
}

static void update_total_tokens(tau_usage_totals *totals) {
	totals->total_tokens = add_tokens(add_tokens(totals->input, totals->output),
									  add_tokens(totals->cache_read, totals->cache_write));
}

void tau_usage_totals_init(tau_usage_totals *totals) {
	if (totals != NULL) {
		memset(totals, 0, sizeof(*totals));
	}
}

void tau_usage_totals_add(tau_usage_totals *totals, const tau_ai_usage *usage) {
	if (totals == NULL || usage == NULL) {
		return;
	}
	totals->input = add_tokens(totals->input, usage->input);
	totals->output = add_tokens(totals->output, usage->output);
	totals->cache_read = add_tokens(totals->cache_read, usage->cache_read);
	totals->cache_write = add_tokens(totals->cache_write, usage->cache_write);
	totals->cost_input += usage->cost_input;
	totals->cost_output += usage->cost_output;
	totals->cost_cache_read += usage->cost_cache_read;
	totals->cost_cache_write += usage->cost_cache_write;
	totals->cost_total += usage->cost_total;
	update_total_tokens(totals);
}

static size_t count_tool_calls(const tau_ai_message *message) {
	size_t count = 0;
	size_t i;

	if (message == NULL) {
		return 0;
	}
	for (i = 0; i < message->content_len; i++) {
		if (message->content[i].type == TAU_AI_CONTENT_TOOL_CALL) {
			count++;
		}
	}
	return count;
}

int tau_session_stats_get(const tau_session *session, tau_session_stats *out,
						  tau_err *err) {
	size_t count;
	size_t i;

	if (session == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "usage", "null session or output");
		return TAU_ERR_INVALID;
	}
	memset(out, 0, sizeof(*out));
	count = tau_session_entry_count(session);
	for (i = 0; i < count; i++) {
		tau_session_entry_view view;
		int rc = tau_session_entry_at(session, i, &view);

		if (rc != TAU_OK) {
			tau_err_set(err, rc, "usage", "failed to read session entry %zu", i);
			return rc;
		}
		if (view.type == NULL) {
			continue;
		}
		if (strcmp(view.type, "usage") == 0 || strcmp(view.type, "compaction") == 0 ||
			strcmp(view.type, "branch_summary") == 0) {
			if (view.usage != NULL) {
				tau_usage_totals_add(&out->usage, view.usage);
			}
			continue;
		}
		if (strcmp(view.type, "message") != 0 || view.message == NULL) {
			continue;
		}
		out->total_messages++;
		if (view.message->role == TAU_AI_ROLE_USER) {
			out->user_messages++;
		} else if (view.message->role == TAU_AI_ROLE_ASSISTANT) {
			out->assistant_messages++;
			out->tool_calls += count_tool_calls(view.message);
			if (view.usage != NULL) {
				tau_usage_totals_add(&out->usage, view.usage);
			}
		} else if (view.message->role == TAU_AI_ROLE_TOOL_RESULT) {
			out->tool_results++;
			if (view.usage != NULL) {
				tau_usage_totals_add(&out->usage, view.usage);
			}
		}
	}
	return TAU_OK;
}
