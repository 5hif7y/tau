#ifndef TAU_CODING_USAGE_H
#define TAU_CODING_USAGE_H

#include <stddef.h>
#include <stdint.h>

#include "ai/types.h"
#include "coding/session.h"
#include "core/err.h"

/*
 * Aggregated token and cost totals. `total_tokens` is the sum of input,
 * output, cache read, and cache write, matching pi's SessionStats.
 */
typedef struct {
	uint64_t input;
	uint64_t output;
	uint64_t cache_read;
	uint64_t cache_write;
	uint64_t total_tokens;
	double cost_input;
	double cost_output;
	double cost_cache_read;
	double cost_cache_write;
	double cost_total;
} tau_usage_totals;

/*
 * Session statistics over every entry, including history compacted away, so
 * token and cost totals reflect what was billed across the session.
 */
typedef struct {
	size_t user_messages;
	size_t assistant_messages;
	size_t tool_calls;
	size_t tool_results;
	size_t total_messages;
	tau_usage_totals usage;
} tau_session_stats;

void tau_usage_totals_init(tau_usage_totals *totals);

/* Add one usage record. Token counters saturate instead of wrapping. */
void tau_usage_totals_add(tau_usage_totals *totals, const tau_ai_usage *usage);

/*
 * Aggregate usage and message counts over all session entries. Message usage
 * is counted for assistant and tool-result messages; usage/compaction and
 * branch_summary entries contribute their stored usage when present.
 */
int tau_session_stats_get(const tau_session *session, tau_session_stats *out,
						  tau_err *err);

#endif
