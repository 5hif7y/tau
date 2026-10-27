#ifndef TAU_CODING_SESSION_H
#define TAU_CODING_SESSION_H

#include <stddef.h>
#include <stdint.h>

#include "ai/types.h"
#include "core/err.h"
#include "core/str.h"

#define TAU_SESSION_VERSION 3

/*
 * Append-only session tree backed by pi's JSONL v3 format.
 *
 * Every entry has an id and a parentId; the session tracks a leaf that new
 * entries attach to. The header is written once and is not an entry.
 *
 * A session created with a NULL path stays in memory. Otherwise the file is
 * created lazily when the first message is appended (or by tau_session_flush).
 */
typedef struct tau_session tau_session;

typedef struct {
	const char *command;
	const char *output;
	int exit_code;
	bool has_exit_code;
	bool cancelled;
	bool truncated;
	const char *full_output_path;
	int64_t timestamp_ms;
	bool exclude_from_context;
} tau_bash_execution;

typedef struct {
	const char *type;
	const char *id;
	const char *parent_id;
	const char *timestamp;
	/* Non-NULL only for type == "message". */
	const tau_ai_message *message;
	/*
	 * Usage reported by this entry: the message usage for message entries, or
	 * the stored usage for usage/compaction/branch_summary entries. NULL when
	 * the entry has no usage.
	 */
	const tau_ai_usage *usage;
	/* Set for type == "compaction" or "branch_summary" when present. */
	const char *summary;
	const char *first_kept_entry_id;
	uint64_t tokens_before;
	/* Parsed timestamp in Unix milliseconds; 0 when it cannot be parsed. */
	int64_t timestamp_ms;
	/* Set for type == "branch_summary". */
	const char *branch_from_id;
	/* Set for type == "custom_message". */
	const char *custom_type;
	const char *custom_content_json;
	bool custom_display;
	/* Raw JSON for custom_message/branch_summary details, when present. */
	const char *details_json;
	/* Set when the entry is a stored bashExecution message. */
	bool has_bash_execution;
	const char *bash_command;
	const char *bash_output;
	int bash_exit_code;
	bool bash_has_exit_code;
	bool bash_cancelled;
	bool bash_truncated;
	const char *bash_full_output_path;
	int64_t bash_timestamp_ms;
	bool bash_exclude_from_context;
} tau_session_entry_view;

int tau_session_new(const char *cwd, const char *path, tau_session **out, tau_err *err);
int tau_session_new_with_id(const char *cwd, const char *path, const char *id,
							tau_session **out, tau_err *err);

/*
 * Session storage discovery. The default directory mirrors pi:
 * $TAU_CODING_AGENT_SESSION_DIR, or $TAU_CODING_AGENT_DIR/sessions/<encoded-cwd>,
 * with PI_CODING_AGENT_* accepted as a compatibility fallback.
 */
int tau_session_default_dir(const char *cwd, tau_str *out, tau_err *err);
int tau_session_default_path(const char *dir, const char *id, tau_str *out, tau_err *err);
int tau_session_find_recent(const char *dir, const char *cwd, tau_str *out, bool *found,
							tau_err *err);
int tau_session_find_id(const char *dir, const char *id, tau_str *out, bool *found,
						tau_err *err);
int tau_session_open(const char *path, tau_session **out, tau_err *err);
void tau_session_free(tau_session *session);

const char *tau_session_id(const tau_session *session);
const char *tau_session_path(const tau_session *session);
const char *tau_session_cwd(const tau_session *session);
const char *tau_session_name(const tau_session *session);
const char *tau_session_leaf_id(const tau_session *session);
size_t tau_session_entry_count(const tau_session *session);
int tau_session_entry_at(const tau_session *session, size_t index,
						 tau_session_entry_view *out);
/* Copy one entry's stored JSONL object (without a newline) into out. */
int tau_session_entry_json(const tau_session *session, size_t index, tau_str *out,
						   tau_err *err);

/* Indices of the root-to-leaf path, in chronological order. */
int tau_session_branch_indices(const tau_session *session, size_t **out, size_t *out_len,
						   tau_err *err);

/*
 * Deep-copied messages on the active leaf-to-root path, in chronological
 * order. If the path contains a compaction entry, the first message is a user
 * message carrying the summary and only entries from firstKeptEntryId onward
 * are projected. custom_message entries become user messages and
 * branch_summary entries become user messages wrapped in branch-summary
 * markers, matching pi's convertToLlm projection. The returned array must be
 * freed with tau_session_active_messages_free(). It is empty when the leaf is
 * NULL.
 */
int tau_session_active_messages(const tau_session *session, tau_ai_message **out,
							size_t *out_len, tau_err *err);
void tau_session_active_messages_free(tau_ai_message *messages, size_t len);

/*
 * Serialize the active context as a JSON array of agent messages. Unlike
 * tau_session_active_messages(), bashExecution messages are kept in their
 * stored shape instead of being projected to user text. custom_message and
 * branch_summary entries use pi's custom and branchSummary roles, and
 * compaction uses compactionSummary. The result is a single JSON array
 * (without a newline) and is used by RPC get_messages.
 */
int tau_session_active_messages_json(const tau_session *session, tau_str *out, tau_err *err);

/*
 * Number of messages in the same projection as
 * tau_session_active_messages_json(): the compaction summary plus message,
 * custom_message, and valid branch_summary entries after firstKeptEntryId,
 * including bashExecution messages. This is what RPC get_state reports as
 * messageCount.
 */
int tau_session_active_message_count(const tau_session *session, size_t *out, tau_err *err);

/*
 * Serialize the session header as a single JSON object (without a newline).
 * The result is the first JSONL line emitted by --mode json.
 */
int tau_session_header_json(const tau_session *session, tau_str *out, tau_err *err);

/*
 * Append entries. out_id is optional; when non-NULL it receives a malloc'd
 * entry id owned by the caller. Message appends persist the file immediately;
 * setup entries stay in memory until a message is appended or flush/write runs.
 */
int tau_session_append_message(tau_session *session, const tau_ai_message *message,
							   char **out_id, tau_err *err);
/*
 * Append a pi-compatible bashExecution message entry (type "message" with
 * message.role == "bashExecution"). The entry is persisted immediately.
 */
int tau_session_append_bash_execution(tau_session *session, const tau_bash_execution *bash,
									  char **out_id, tau_err *err);
int tau_session_append_model_change(tau_session *session, const char *provider,
									const char *model_id, char **out_id, tau_err *err);
int tau_session_append_thinking_level_change(tau_session *session, const char *level,
											 char **out_id, tau_err *err);
/* Append a session_info display name; CR/LF runs collapse to one space. */
int tau_session_append_session_info(tau_session *session, const char *name, char **out_id,
									tau_err *err);
/* Set parentSession before the header is written; TAU_ERR_STATE afterwards. */
int tau_session_set_parent_session(tau_session *session, const char *parent, tau_err *err);
int tau_session_append_usage(tau_session *session, const char *kind, const char *provider,
							 const char *model, const tau_ai_usage *usage, const char *note,
							 char **out_id, tau_err *err);
int tau_session_append_compaction(tau_session *session, const char *summary,
								  const char *first_kept_entry_id, uint64_t tokens_before,
								  const tau_ai_usage *usage, char **out_id, tau_err *err);

/*
 * Branching changes only the in-memory leaf; existing entries stay untouched.
 * The next append creates a child of entry_id (or a new root after reset).
 */
int tau_session_branch(tau_session *session, const char *entry_id, tau_err *err);
void tau_session_reset_leaf(tau_session *session);

/*
 * Fork a session into a new file: a fresh header (new id/timestamp/cwd and
 * parentSession=source path) plus copies of every entry from the source.
 * A NULL path creates an in-memory fork.
 */
int tau_session_fork(const tau_session *source, const char *cwd, const char *path,
					 tau_session **out, tau_err *err);

/*
 * Write a new session containing only the root-to-leaf path selected by
 * leaf_id (or the source leaf when NULL). Entries keep their IDs and parent
 * links; the header gets a new ID, timestamp, cwd, and parentSession.
 * A NULL path creates an in-memory branch.
 */
int tau_session_create_branched(const tau_session *source, const char *leaf_id,
								 const char *cwd, const char *path,
								 tau_session **out, tau_err *err);

/* Write header + all entries, replacing the file if it already exists. */
int tau_session_write(tau_session *session, tau_err *err);
/* Write the header and all entries only if the file has not been flushed. */
int tau_session_flush(tau_session *session, tau_err *err);

/* Serialize one message using pi's Message JSON shape (without a newline). */
int tau_session_message_to_json(const tau_ai_message *message, tau_str *out, tau_err *err);

#endif
