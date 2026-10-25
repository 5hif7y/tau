#ifndef TAU_CODING_EVENTS_H
#define TAU_CODING_EVENTS_H

#include "agent/types.h"
#include "core/err.h"
#include "core/str.h"

/*
 * Serialize one agent event as a compact JSON object (without a newline).
 * The shape follows pi's JSON mode: session lifecycle events are JSONL records
 * with the same type names as the agent events.
 */
int tau_agent_event_to_json(const tau_agent_event *event, tau_str *out, tau_err *err);

#endif
