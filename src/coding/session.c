#include "coding/session.h"
#include "coding/settings.h"

#include "core/base64.h"
#include "core/buf.h"
#include "core/uuid.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "platform/proc.h"
#include "platform/time.h"

#include "yyjson.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
	char *type;
	char *id;
	char *parent_id;
	char *timestamp;
	char *json;
	tau_ai_message message;
	bool has_message;
	tau_ai_usage usage;
	bool has_usage;
	char *summary;
	char *first_kept_entry_id;
	char *name;
	char *custom_type;
	char *custom_content_json;
	bool custom_display;
	char *details_json;
	char *branch_from_id;
	int64_t timestamp_ms;
	uint64_t tokens_before;
	bool has_bash_execution;
	char *bash_command;
	char *bash_output;
	size_t bash_output_len;
	char *bash_full_output_path;
	int bash_exit_code;
	bool bash_has_exit_code;
	bool bash_cancelled;
	bool bash_truncated;
	bool bash_exclude_from_context;
	int64_t bash_timestamp;
} session_entry;

struct tau_session {
	char *id;
	char *timestamp;
	char *cwd;
	char *parent_session;
	char *name;
	char *path;
	int version;
	session_entry *entries;
	size_t len;
	size_t cap;
	char *leaf_id;
	bool flushed;
	size_t written;
};

static char *dup_cstr(const char *text, tau_err *err) {
	char *copy;
	size_t len;

	if (text == NULL) {
		return NULL;
	}
	len = strlen(text);
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory copying string");
		return NULL;
	}
	memcpy(copy, text, len + 1);
	return copy;
}

static char *dup_trimmed(const char *text, tau_err *err) {
	const char *start;
	const char *end;
	size_t len;
	char *copy;

	if (text == NULL) {
		return NULL;
	}
	start = text;
	end = text + strlen(text);
	while (start < end && isspace((unsigned char)*start)) {
		start++;
	}
	while (end > start && isspace((unsigned char)end[-1])) {
		end--;
	}
	len = (size_t)(end - start);
	if (len == 0) {
		return NULL;
	}
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory copying name");
		return NULL;
	}
	memcpy(copy, start, len);
	copy[len] = '\0';
	return copy;
}

static char *sanitize_session_name(const char *name, tau_err *err) {
	tau_str sanitized;
	char *copy;
	bool in_break = false;
	size_t i;
	int rc;

	if (name == NULL) {
		return NULL;
	}
	tau_str_init(&sanitized);
	for (i = 0; name[i] != '\0'; i++) {
		char ch = name[i];

		if (ch == '\r' || ch == '\n') {
			if (in_break) {
				continue;
			}
			ch = ' ';
			in_break = true;
		} else {
			in_break = false;
		}
		rc = tau_str_append(&sanitized, &ch, 1, err);
		if (rc != TAU_OK) {
			tau_str_free(&sanitized);
			return NULL;
		}
	}
	copy = dup_trimmed(sanitized.data, err);
	tau_str_free(&sanitized);
	return copy;
}

static int set_string(char **field, const char *value, tau_err *err) {
	char *copy = NULL;

	if (value != NULL) {
		copy = dup_cstr(value, err);
		if (copy == NULL) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	free(*field);
	*field = copy;
	return TAU_OK;
}

static void format_iso(int64_t millis, char out[64]) {
	time_t seconds = (time_t)(millis / 1000);
	int ms = (int)(millis % 1000);
	struct tm tm;
	char base[32];

	if (ms < 0) {
		ms += 1000;
		seconds--;
	}
	if (gmtime_r(&seconds, &tm) == NULL ||
		strftime(base, sizeof(base), "%Y-%m-%dT%H:%M:%S", &tm) == 0) {
		(void)snprintf(out, 64, "1970-01-01T00:00:00.000Z");
		return;
	}
	(void)snprintf(out, 64, "%s.%03dZ", base, ms);
}

static int64_t days_from_civil(int year, unsigned month, unsigned day) {
	int era;
	int adjusted_month;
	unsigned year_of_era;
	unsigned day_of_year;
	unsigned day_of_era;

	year -= month <= 2;
	era = (year >= 0 ? year : year - 399) / 400;
	year_of_era = (unsigned)(year - era * 400);
	adjusted_month = (int)month + (month > 2 ? -3 : 9);
	day_of_year = (unsigned)((153 * adjusted_month + 2) / 5 + (int)day - 1);
	day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
	return (int64_t)era * 146097 + (int64_t)day_of_era - 719468;
}

static int64_t parse_iso_millis(const char *text) {
	int year;
	int month;
	int day;
	int hour;
	int minute;
	int second;
	int millis = 0;
	int fields;

	if (text == NULL) {
		return 0;
	}
	fields = sscanf(text, "%d-%d-%dT%d:%d:%d.%d", &year, &month, &day, &hour, &minute,
					&second, &millis);
	if (fields < 6) {
		return 0;
	}
	if (month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 ||
		minute < 0 || minute > 59 || second < 0 || second > 60) {
		return 0;
	}
	return ((days_from_civil(year, (unsigned)month, (unsigned)day) * 24 + hour) * 60 + minute) *
			   60 * 1000 +
		   (int64_t)second * 1000 + millis;
}

static void timestamp_now(char out[64]) {
	struct timespec ts;

	if (clock_gettime(CLOCK_REALTIME, &ts) == 0) {
		format_iso((int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000), out);
	} else {
		format_iso((int64_t)time(NULL) * 1000, out);
	}
}

static int resolve_cwd(const char *cwd, tau_str *out, tau_err *err) {
	tau_str current;
	int rc;

	if (cwd != NULL && cwd[0] != '\0') {
		if (tau_path_is_absolute(cwd)) {
			return tau_path_normalize(cwd, out, err);
		}
		tau_str_init(&current);
		rc = tau_proc_cwd(&current, err);
		if (rc == TAU_OK) {
			rc = tau_path_join(out, current.data, cwd, err);
		}
		tau_str_free(&current);
		return rc;
	}
	return tau_proc_cwd(out, err);
}

static int resolve_path(const char *base, const char *path, tau_str *out, tau_err *err) {
	if (path == NULL || path[0] == '\0') {
		tau_err_set(err, TAU_ERR_INVALID, "session", "empty session path");
		return TAU_ERR_INVALID;
	}
	if (tau_path_is_absolute(path)) {
		return tau_path_normalize(path, out, err);
	}
	return tau_path_join(out, base, path, err);
}

static bool valid_session_id(const char *id) {
	size_t len;
	size_t i;

	if (id == NULL || id[0] == '\0') {
		return false;
	}
	len = strlen(id);
	if (len > 128 || !isalnum((unsigned char)id[0]) || !isalnum((unsigned char)id[len - 1])) {
		return false;
	}
	for (i = 1; i + 1 < len; i++) {
		unsigned char ch = (unsigned char)id[i];

		if (!isalnum(ch) && ch != '-' && ch != '_' && ch != '.') {
			return false;
		}
	}
	return true;
}

int tau_session_default_dir(const char *cwd, tau_str *out, tau_err *err) {
	const char *env = getenv("TAU_CODING_AGENT_SESSION_DIR");
	tau_str resolved_cwd;
	tau_str sessions;
	tau_str safe;
	int rc;

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null output");
		return TAU_ERR_INVALID;
	}
	if (env == NULL || env[0] == '\0') {
		env = getenv("PI_CODING_AGENT_SESSION_DIR");
	}
	if (env != NULL && env[0] != '\0') {
		rc = tau_path_expand_tilde(env, out, err);
		if (rc == TAU_OK) {
			rc = tau_fs_mkdir_p_mode(out->data, 0700, err);
		}
		return rc;
	}
	tau_str_init(&resolved_cwd);
	tau_str_init(&sessions);
	tau_str_init(&safe);
	rc = resolve_cwd(cwd, &resolved_cwd, err);
	if (rc == TAU_OK) {
		rc = tau_settings_agent_dir(&sessions, err);
	}
	if (rc == TAU_OK) {
		rc = tau_path_join(out, sessions.data, "sessions", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&safe, "--", err);
	}
	if (rc == TAU_OK) {
		const char *path = resolved_cwd.data;

		if (path[0] == '/') {
			path++;
		}
		for (; *path != '\0' && rc == TAU_OK; path++) {
			char ch = *path;

			if (ch == '/' || ch == '\\' || ch == ':') {
				ch = '-';
			}
			rc = tau_str_append(&safe, &ch, 1, err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&safe, "--", err);
	}
	if (rc == TAU_OK) {
		rc = tau_path_join(out, out->data, safe.data, err);
	}
	if (rc == TAU_OK) {
		rc = tau_fs_mkdir_p_mode(out->data, 0700, err);
	}
	tau_str_free(&safe);
	tau_str_free(&sessions);
	tau_str_free(&resolved_cwd);
	return rc;
}

int tau_session_default_path(const char *dir, const char *id, tau_str *out, tau_err *err) {
	char timestamp[64];
	tau_str filename;
	size_t i;
	int rc;

	if (dir == NULL || out == NULL || !valid_session_id(id)) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "invalid session directory or id");
		return TAU_ERR_INVALID;
	}
	timestamp_now(timestamp);
	for (i = 0; timestamp[i] != '\0'; i++) {
		if (timestamp[i] == ':' || timestamp[i] == '.') {
			timestamp[i] = '-';
		}
	}
	tau_str_init(&filename);
	rc = tau_str_append_cstr(&filename, timestamp, err);
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&filename, "_", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&filename, id, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&filename, ".jsonl", err);
	}
	if (rc == TAU_OK) {
		rc = tau_path_join(out, dir, filename.data, err);
	}
	tau_str_free(&filename);
	return rc;
}

static int compare_dir_desc(const void *a, const void *b) {
	const tau_fs_dir_entry *left = (const tau_fs_dir_entry *)a;
	const tau_fs_dir_entry *right = (const tau_fs_dir_entry *)b;

	return -strcmp(left->name, right->name);
}

static bool jsonl_name(const char *name) {
	size_t len = name != NULL ? strlen(name) : 0;

	return len >= 6 && strcmp(name + len - 6, ".jsonl") == 0;
}

int tau_session_find_recent(const char *dir, const char *cwd, tau_str *out, bool *found,
							tau_err *err) {
	tau_fs_dir_entry *entries = NULL;
	tau_str resolved_cwd;
	size_t count = 0;
	size_t i;
	int rc;

	if (dir == NULL || out == NULL || found == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null directory or output");
		return TAU_ERR_INVALID;
	}
	*found = false;
	if (!tau_fs_exists(dir)) {
		return TAU_OK;
	}
	tau_str_init(&resolved_cwd);
	if (cwd != NULL) {
		rc = resolve_cwd(cwd, &resolved_cwd, err);
		if (rc != TAU_OK) {
			tau_str_free(&resolved_cwd);
			return rc;
		}
	}
	rc = tau_fs_list_dir(dir, &entries, &count, err);
	if (rc != TAU_OK) {
		tau_str_free(&resolved_cwd);
		return rc;
	}
	if (count > 1) {
		qsort(entries, count, sizeof(*entries), compare_dir_desc);
	}
	for (i = 0; i < count && !*found; i++) {
		tau_str path;
		tau_session *session = NULL;
		tau_err scan_err;

		if (entries[i].is_dir || entries[i].is_symlink || !jsonl_name(entries[i].name)) {
			continue;
		}
		tau_str_init(&path);
		tau_err_clear(&scan_err);
		rc = tau_path_join(&path, dir, entries[i].name, err);
		if (rc == TAU_OK && tau_session_open(path.data, &session, &scan_err) == TAU_OK) {
			if (cwd == NULL || strcmp(tau_session_cwd(session), resolved_cwd.data) == 0) {
				rc = tau_str_set(out, path.data, path.len, err);
				if (rc == TAU_OK) {
					*found = true;
				}
			}
			tau_session_free(session);
		}
		tau_str_free(&path);
		if (rc != TAU_OK) {
			break;
		}
	}
	tau_fs_dir_entries_free(entries, count);
	tau_str_free(&resolved_cwd);
	return rc;
}

int tau_session_find_id(const char *dir, const char *id, tau_str *out, bool *found,
						tau_err *err) {
	tau_fs_dir_entry *entries = NULL;
	size_t count = 0;
	size_t i;
	int rc;

	if (dir == NULL || id == NULL || out == NULL || found == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null directory, id, or output");
		return TAU_ERR_INVALID;
	}
	*found = false;
	if (!tau_fs_exists(dir)) {
		return TAU_OK;
	}
	rc = tau_fs_list_dir(dir, &entries, &count, err);
	if (rc != TAU_OK) {
		return rc;
	}
	for (i = 0; i < count && !*found; i++) {
		tau_str path;
		tau_session *session = NULL;
		tau_err scan_err;

		if (entries[i].is_dir || entries[i].is_symlink || !jsonl_name(entries[i].name)) {
			continue;
		}
		tau_str_init(&path);
		tau_err_clear(&scan_err);
		rc = tau_path_join(&path, dir, entries[i].name, err);
		if (rc == TAU_OK && tau_session_open(path.data, &session, &scan_err) == TAU_OK) {
			if (strcmp(tau_session_id(session), id) == 0) {
				rc = tau_str_set(out, path.data, path.len, err);
				if (rc == TAU_OK) {
					*found = true;
				}
			}
			tau_session_free(session);
		}
		tau_str_free(&path);
		if (rc != TAU_OK) {
			break;
		}
	}
	tau_fs_dir_entries_free(entries, count);
	return rc;
}

static void entry_free(session_entry *entry) {
	if (entry == NULL) {
		return;
	}
	free(entry->type);
	free(entry->id);
	free(entry->parent_id);
	free(entry->timestamp);
	free(entry->json);
	free(entry->summary);
	free(entry->first_kept_entry_id);
	free(entry->name);
	free(entry->custom_type);
	free(entry->custom_content_json);
	free(entry->details_json);
	free(entry->branch_from_id);
	free(entry->bash_command);
	free(entry->bash_output);
	free(entry->bash_full_output_path);
	if (entry->has_message) {
		tau_ai_message_free(&entry->message);
	}
	memset(entry, 0, sizeof(*entry));
}

static int entry_copy(session_entry *dst, const session_entry *src, tau_err *err) {
	int rc = TAU_OK;

	memset(dst, 0, sizeof(*dst));
	dst->type = dup_cstr(src->type, err);
	dst->id = dup_cstr(src->id, err);
	dst->parent_id = dup_cstr(src->parent_id, err);
	dst->timestamp = dup_cstr(src->timestamp, err);
	dst->json = dup_cstr(src->json, err);
	dst->summary = dup_cstr(src->summary, err);
	dst->first_kept_entry_id = dup_cstr(src->first_kept_entry_id, err);
	dst->name = dup_cstr(src->name, err);
	dst->custom_type = dup_cstr(src->custom_type, err);
	dst->custom_content_json = dup_cstr(src->custom_content_json, err);
	dst->custom_display = src->custom_display;
	dst->details_json = dup_cstr(src->details_json, err);
	dst->branch_from_id = dup_cstr(src->branch_from_id, err);
	dst->timestamp_ms = src->timestamp_ms;
	dst->tokens_before = src->tokens_before;
	dst->usage = src->usage;
	dst->has_usage = src->has_usage;
	dst->has_bash_execution = src->has_bash_execution;
	dst->bash_command = dup_cstr(src->bash_command, err);
	dst->bash_output = dup_cstr(src->bash_output, err);
	dst->bash_output_len = src->bash_output_len;
	dst->bash_full_output_path = dup_cstr(src->bash_full_output_path, err);
	dst->bash_exit_code = src->bash_exit_code;
	dst->bash_has_exit_code = src->bash_has_exit_code;
	dst->bash_cancelled = src->bash_cancelled;
	dst->bash_truncated = src->bash_truncated;
	dst->bash_exclude_from_context = src->bash_exclude_from_context;
	dst->bash_timestamp = src->bash_timestamp;
	if (dst->type == NULL || dst->id == NULL || dst->timestamp == NULL ||
		dst->json == NULL || (src->parent_id != NULL && dst->parent_id == NULL) ||
		(src->summary != NULL && dst->summary == NULL) ||
		(src->first_kept_entry_id != NULL && dst->first_kept_entry_id == NULL) ||
		(src->name != NULL && dst->name == NULL) ||
		(src->custom_type != NULL && dst->custom_type == NULL) ||
		(src->custom_content_json != NULL && dst->custom_content_json == NULL) ||
		(src->details_json != NULL && dst->details_json == NULL) ||
		(src->branch_from_id != NULL && dst->branch_from_id == NULL) ||
		(src->bash_command != NULL && dst->bash_command == NULL) ||
		(src->bash_output != NULL && dst->bash_output == NULL) ||
		(src->bash_full_output_path != NULL && dst->bash_full_output_path == NULL)) {
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (rc == TAU_OK && src->has_message) {
		rc = tau_ai_message_copy(&dst->message, &src->message, err);
		if (rc == TAU_OK) {
			dst->has_message = true;
		}
	}
	if (rc != TAU_OK) {
		entry_free(dst);
	}
	return rc;
}

static int ensure_capacity(tau_session *session, size_t extra, tau_err *err) {
	session_entry *next;
	size_t cap;

	if (extra > SIZE_MAX - session->len) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "too many session entries");
		return TAU_ERR_NOMEM;
	}
	if (session->len + extra <= session->cap) {
		return TAU_OK;
	}
	cap = session->cap == 0 ? 16 : session->cap;
	while (cap < session->len + extra) {
		if (cap > SIZE_MAX / 2) {
			tau_err_set(err, TAU_ERR_NOMEM, "session", "too many session entries");
			return TAU_ERR_NOMEM;
		}
		cap *= 2;
	}
	if (cap > SIZE_MAX / sizeof(*next)) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "too many session entries");
		return TAU_ERR_NOMEM;
	}
	next = (session_entry *)realloc(session->entries, cap * sizeof(*next));
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory growing session");
		return TAU_ERR_NOMEM;
	}
	memset(next + session->cap, 0, (cap - session->cap) * sizeof(*next));
	session->entries = next;
	session->cap = cap;
	return TAU_OK;
}

static bool entry_id_exists(const tau_session *session, const char *id) {
	size_t i;

	for (i = 0; i < session->len; i++) {
		if (session->entries[i].id != NULL && strcmp(session->entries[i].id, id) == 0) {
			return true;
		}
	}
	return false;
}

static int generate_id(const tau_session *session, char **out, tau_err *err) {
	char uuid[37];
	char *id;
	int attempt;

	for (attempt = 0; attempt < 10; attempt++) {
		if (tau_uuid_v4_string(uuid, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		id = (char *)malloc(9);
		if (id == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory generating id");
			return TAU_ERR_NOMEM;
		}
		memcpy(id, uuid, 8);
		id[8] = '\0';
		if (!entry_id_exists(session, id)) {
			*out = id;
			return TAU_OK;
		}
		free(id);
	}
	id = dup_cstr(uuid, err);
	if (id == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	*out = id;
	return TAU_OK;
}

static int add_str(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, const char *value,
				   tau_err *err) {
	if (!yyjson_mut_obj_add_strcpy(doc, obj, key, value != NULL ? value : "")) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_int(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, int64_t value,
				   tau_err *err) {
	if (!yyjson_mut_obj_add_int(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_real(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, double value,
					tau_err *err) {
	if (!yyjson_mut_obj_add_real(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_bool(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, bool value,
					tau_err *err) {
	if (!yyjson_mut_obj_add_bool(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_null(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, tau_err *err) {
	if (!yyjson_mut_obj_add_null(doc, obj, key)) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_val(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key,
				   yyjson_mut_val *value, tau_err *err) {
	if (!yyjson_mut_obj_add_val(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int serialize_doc(yyjson_mut_doc *doc, tau_str *out, tau_err *err) {
	char *text;
	size_t len = 0;
	int rc;

	text = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &len);
	if (text == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "session", "failed to serialize JSON");
		return TAU_ERR_JSON;
	}
	rc = tau_str_set(out, text, len, err);
	free(text);
	return rc;
}

static const char *message_api(const tau_ai_message *message) {
	if (message->provider == NULL) {
		return "unknown";
	}
	if (strcmp(message->provider, "anthropic") == 0) {
		return "anthropic-messages";
	}
	if (strcmp(message->provider, "openai") == 0) {
		return "openai-completions";
	}
	if (strcmp(message->provider, "faux") == 0) {
		return "faux";
	}
	return message->provider;
}

static bool usage_is_zero(const tau_ai_usage *usage) {
	return usage->input == 0 && usage->output == 0 && usage->cache_read == 0 &&
		   usage->cache_write == 0 && usage->cost_input == 0 && usage->cost_output == 0 &&
		   usage->cost_cache_read == 0 && usage->cost_cache_write == 0 && usage->cost_total == 0;
}

static int usage_to_json(yyjson_mut_doc *doc, const tau_ai_usage *usage, yyjson_mut_val **out,
						 tau_err *err) {
	yyjson_mut_val *obj = yyjson_mut_obj(doc);
	yyjson_mut_val *cost;

	if (obj == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building usage");
		return TAU_ERR_NOMEM;
	}
	if (add_int(doc, obj, "input", (int64_t)usage->input, err) != TAU_OK ||
		add_int(doc, obj, "output", (int64_t)usage->output, err) != TAU_OK ||
		add_int(doc, obj, "cacheRead", (int64_t)usage->cache_read, err) != TAU_OK ||
		add_int(doc, obj, "cacheWrite", (int64_t)usage->cache_write, err) != TAU_OK ||
		add_int(doc, obj, "totalTokens", (int64_t)(usage->input + usage->output), err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	cost = yyjson_mut_obj(doc);
	if (cost == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building usage");
		return TAU_ERR_NOMEM;
	}
	if (add_real(doc, cost, "input", usage->cost_input, err) != TAU_OK ||
		add_real(doc, cost, "output", usage->cost_output, err) != TAU_OK ||
		add_real(doc, cost, "cacheRead", usage->cost_cache_read, err) != TAU_OK ||
		add_real(doc, cost, "cacheWrite", usage->cost_cache_write, err) != TAU_OK ||
		add_real(doc, cost, "total", usage->cost_total, err) != TAU_OK ||
		add_val(doc, obj, "cost", cost, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	*out = obj;
	return TAU_OK;
}

static int content_to_json(yyjson_mut_doc *doc, yyjson_mut_val *array,
						   const tau_ai_content *content, tau_err *err) {
	yyjson_mut_val *obj = yyjson_mut_obj(doc);

	if (obj == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building content");
		return TAU_ERR_NOMEM;
	}
	switch (content->type) {
	case TAU_AI_CONTENT_TEXT:
		if (add_str(doc, obj, "type", "text", err) != TAU_OK ||
			add_str(doc, obj, "text", content->text, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		break;
	case TAU_AI_CONTENT_THINKING:
		if (add_str(doc, obj, "type", "thinking", err) != TAU_OK ||
			add_str(doc, obj, "thinking", content->text, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		if (content->signature != NULL &&
			add_str(doc, obj, "thinkingSignature", content->signature, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		break;
	case TAU_AI_CONTENT_IMAGE: {
		tau_str encoded;
		int rc;

		tau_str_init(&encoded);
		rc = tau_base64_encode(content->data, content->data_len, &encoded, err);
		if (rc != TAU_OK) {
			tau_str_free(&encoded);
			return rc;
		}
		rc = add_str(doc, obj, "type", "image", err);
		if (rc == TAU_OK) {
			rc = add_str(doc, obj, "data", tau_str_cstr(&encoded), err);
		}
		if (rc == TAU_OK) {
			rc = add_str(doc, obj, "mimeType", content->mime_type, err);
		}
		tau_str_free(&encoded);
		if (rc != TAU_OK) {
			return rc;
		}
		break;
	}
	case TAU_AI_CONTENT_TOOL_CALL: {
		yyjson_doc *parsed = NULL;
		yyjson_mut_val *arguments;
		bool valid = false;

		if (content->arguments_json != NULL && content->arguments_json[0] != '\0') {
			parsed = yyjson_read(content->arguments_json, strlen(content->arguments_json),
								 YYJSON_READ_NOFLAG);
			if (parsed != NULL) {
				yyjson_val *root = yyjson_doc_get_root(parsed);

				if (root != NULL && yyjson_is_obj(root)) {
					arguments = yyjson_val_mut_copy(doc, root);
					valid = arguments != NULL;
				}
			}
		}
		if (!valid) {
			arguments = yyjson_mut_obj(doc);
		}
		if (add_str(doc, obj, "type", "toolCall", err) != TAU_OK ||
			add_str(doc, obj, "id", content->tool_call_id, err) != TAU_OK ||
			add_str(doc, obj, "name", content->tool_name, err) != TAU_OK ||
			add_val(doc, obj, "arguments", arguments, err) != TAU_OK) {
			yyjson_doc_free(parsed);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		if (!valid && content->arguments_json != NULL) {
			if (add_str(doc, obj, "argumentsError", content->arguments_json, err) != TAU_OK) {
				yyjson_doc_free(parsed);
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		}
		yyjson_doc_free(parsed);
		break;
	}
	case TAU_AI_CONTENT_TOOL_RESULT:
		return TAU_OK;
	}
	if (!yyjson_mut_arr_append(array, obj)) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building content");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int message_content_array(yyjson_mut_doc *doc, const tau_ai_message *message,
								 yyjson_mut_val **out, tau_err *err) {
	yyjson_mut_val *array = yyjson_mut_arr(doc);
	size_t i;
	int rc;

	if (array == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building message");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < message->content_len; i++) {
		rc = content_to_json(doc, array, &message->content[i], err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	*out = array;
	return TAU_OK;
}

static int message_to_json_value(yyjson_mut_doc *doc, const tau_ai_message *message,
								 yyjson_mut_val **out, tau_err *err) {
	yyjson_mut_val *obj = yyjson_mut_obj(doc);
	yyjson_mut_val *content;
	int rc;

	if (obj == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building message");
		return TAU_ERR_NOMEM;
	}
	if (add_str(doc, obj, "role", tau_ai_role_name(message->role), err) != TAU_OK ||
		add_int(doc, obj, "timestamp", message->timestamp_ms, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (message->role == TAU_AI_ROLE_TOOL_RESULT) {
		const tau_ai_content *tool = NULL;
		size_t i;
		size_t j;

		for (i = 0; i < message->content_len; i++) {
			if (message->content[i].type == TAU_AI_CONTENT_TOOL_RESULT) {
				tool = &message->content[i];
				break;
			}
		}
		if (tool == NULL) {
			tool = message->content_len != 0 ? &message->content[0] : NULL;
		}
		if (tool != NULL) {
			if (add_str(doc, obj, "toolCallId", tool->tool_call_id, err) != TAU_OK ||
				add_str(doc, obj, "toolName", tool->tool_name, err) != TAU_OK ||
				add_bool(doc, obj, "isError", tool->is_error, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			content = yyjson_mut_arr(doc);
			if (content == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building message");
				return TAU_ERR_NOMEM;
			}
			if (tool->text != NULL) {
				tau_ai_content text;

				memset(&text, 0, sizeof(text));
				text.type = TAU_AI_CONTENT_TEXT;
				text.text = tool->text;
				text.text_len = tool->text_len;
				rc = content_to_json(doc, content, &text, err);
				if (rc != TAU_OK) {
					return rc;
				}
			}
			for (j = 0; j < tool->part_len; j++) {
				rc = content_to_json(doc, content, &tool->parts[j], err);
				if (rc != TAU_OK) {
					return rc;
				}
			}
			if (add_val(doc, obj, "content", content, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		}
		if (!usage_is_zero(&message->usage)) {
			yyjson_mut_val *usage;

			rc = usage_to_json(doc, &message->usage, &usage, err);
			if (rc != TAU_OK) {
				return rc;
			}
			if (add_val(doc, obj, "usage", usage, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		}
	} else {
		rc = message_content_array(doc, message, &content, err);
		if (rc != TAU_OK) {
			return rc;
		}
		if (add_val(doc, obj, "content", content, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	if (message->role == TAU_AI_ROLE_ASSISTANT) {
		yyjson_mut_val *usage;
		int rc_usage;

		if (add_str(doc, obj, "api", message_api(message), err) != TAU_OK ||
			add_str(doc, obj, "provider", message->provider, err) != TAU_OK ||
			add_str(doc, obj, "model", message->model, err) != TAU_OK ||
			add_str(doc, obj, "stopReason", tau_ai_stop_reason_name(message->stop_reason),
					err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		rc_usage = usage_to_json(doc, &message->usage, &usage, err);
		if (rc_usage != TAU_OK) {
			return rc_usage;
		}
		if (add_val(doc, obj, "usage", usage, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		if (message->response_id != NULL &&
			add_str(doc, obj, "responseId", message->response_id, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		if (message->error_message != NULL &&
			add_str(doc, obj, "errorMessage", message->error_message, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	*out = obj;
	return TAU_OK;
}

int tau_session_message_to_json(const tau_ai_message *message, tau_str *out, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	int rc;

	if (message == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null message or output");
		return TAU_ERR_INVALID;
	}
	doc = yyjson_mut_doc_new(NULL);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building message");
		return TAU_ERR_NOMEM;
	}
	rc = message_to_json_value(doc, message, &root, err);
	if (rc == TAU_OK) {
		yyjson_mut_doc_set_root(doc, root);
		rc = serialize_doc(doc, out, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int header_to_doc(const tau_session *session, yyjson_mut_doc **out_doc,
						 yyjson_mut_val **out_root, tau_err *err) {
	yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
	yyjson_mut_val *root;

	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building header");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	if (root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building header");
		return TAU_ERR_NOMEM;
	}
	if (add_str(doc, root, "type", "session", err) != TAU_OK ||
		add_int(doc, root, "version", TAU_SESSION_VERSION, err) != TAU_OK ||
		add_str(doc, root, "id", session->id, err) != TAU_OK ||
		add_str(doc, root, "timestamp", session->timestamp, err) != TAU_OK ||
		add_str(doc, root, "cwd", session->cwd, err) != TAU_OK) {
		yyjson_mut_doc_free(doc);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (session->parent_session != NULL &&
		add_str(doc, root, "parentSession", session->parent_session, err) != TAU_OK) {
		yyjson_mut_doc_free(doc);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	*out_doc = doc;
	*out_root = root;
	return TAU_OK;
}

int tau_session_header_json(const tau_session *session, tau_str *out, tau_err *err) {
	yyjson_mut_doc *doc = NULL;
	yyjson_mut_val *root = NULL;
	int rc;

	if (session == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null session or output");
		return TAU_ERR_INVALID;
	}
	rc = header_to_doc(session, &doc, &root, err);
	if (rc != TAU_OK) {
		return rc;
	}
	yyjson_mut_doc_set_root(doc, root);
	rc = serialize_doc(doc, out, err);
	yyjson_mut_doc_free(doc);
	return rc;
}

static int build_entry(tau_session *session, const char *type, yyjson_mut_doc **out_doc,
					   yyjson_mut_val **out_root, char **out_id, char **out_timestamp,
					   tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	char *id = NULL;
	char timestamp[64];
	int rc;

	rc = generate_id(session, &id, err);
	if (rc != TAU_OK) {
		return rc;
	}
	timestamp_now(timestamp);
	doc = yyjson_mut_doc_new(NULL);
	if (doc == NULL) {
		free(id);
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building entry");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	if (root == NULL) {
		free(id);
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building entry");
		return TAU_ERR_NOMEM;
	}
	if (add_str(doc, root, "type", type, err) != TAU_OK ||
		add_str(doc, root, "id", id, err) != TAU_OK) {
		free(id);
		yyjson_mut_doc_free(doc);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (session->leaf_id != NULL) {
		rc = add_str(doc, root, "parentId", session->leaf_id, err);
	} else {
		rc = add_null(doc, root, "parentId", err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, root, "timestamp", timestamp, err);
	}
	if (rc != TAU_OK) {
		free(id);
		yyjson_mut_doc_free(doc);
		return rc;
	}
	*out_doc = doc;
	*out_root = root;
	*out_id = id;
	*out_timestamp = dup_cstr(timestamp, err);
	if (*out_timestamp == NULL) {
		free(id);
		yyjson_mut_doc_free(doc);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int persist_all(tau_session *session, bool exclusive, tau_err *err) {
	tau_str data;
	tau_str header;
	size_t i;
	int rc;

	if (session->path == NULL) {
		session->flushed = true;
		session->written = session->len;
		return TAU_OK;
	}
	tau_str_init(&data);
	tau_str_init(&header);
	rc = tau_session_header_json(session, &header, err);
	if (rc == TAU_OK) {
		rc = tau_str_append(&data, header.data, header.len, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&data, "\n", err);
	}
	for (i = 0; rc == TAU_OK && i < session->len; i++) {
		rc = tau_str_append_cstr(&data, session->entries[i].json, err);
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(&data, "\n", err);
		}
	}
	if (rc == TAU_OK) {
		if (exclusive) {
			rc = tau_fs_write_file_exclusive(session->path, data.data, data.len, 0600, err);
		} else {
			rc = tau_fs_write_file_mode(session->path, data.data, data.len, 0600, err);
		}
	}
	if (rc == TAU_OK) {
		session->flushed = true;
		session->written = session->len;
	}
	tau_str_free(&header);
	tau_str_free(&data);
	return rc;
}

static int persist_entry(tau_session *session, const session_entry *entry, tau_err *err) {
	tau_str line;
	int rc;

	if (session->path == NULL) {
		return TAU_OK;
	}
	if (!session->flushed) {
		if (entry->has_message || entry->has_bash_execution) {
			return persist_all(session, true, err);
		}
		return TAU_OK;
	}
	tau_str_init(&line);
	rc = tau_str_append_cstr(&line, entry->json, err);
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&line, "\n", err);
	}
	if (rc == TAU_OK) {
		rc = tau_fs_append_file(session->path, line.data, line.len, err);
	}
	if (rc == TAU_OK) {
		session->written = session->len;
	}
	tau_str_free(&line);
	return rc;
}

static int add_entry(tau_session *session, const char *type, yyjson_mut_doc *doc,
					 yyjson_mut_val *root, char *id, char *timestamp,
					 const tau_ai_message *message, char **out_id, tau_err *err) {
	session_entry entry;
	tau_str json;
	char *result_id = NULL;
	bool inserted = false;
	int rc;

	memset(&entry, 0, sizeof(entry));
	tau_str_init(&json);
	if (out_id != NULL) {
		result_id = dup_cstr(id, err);
		if (result_id == NULL) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			goto fail;
		}
	}
	yyjson_mut_doc_set_root(doc, root);
	rc = serialize_doc(doc, &json, err);
	if (rc != TAU_OK) {
		goto fail;
	}
	entry.type = dup_cstr(type, err);
	entry.id = dup_cstr(id, err);
	entry.parent_id = session->leaf_id != NULL ? dup_cstr(session->leaf_id, err) : NULL;
	entry.timestamp = dup_cstr(timestamp, err);
	entry.timestamp_ms = parse_iso_millis(timestamp);
	entry.json = dup_cstr(tau_str_cstr(&json), err);
	if (entry.type == NULL || entry.id == NULL || entry.timestamp == NULL ||
		entry.json == NULL || (session->leaf_id != NULL && entry.parent_id == NULL)) {
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		goto fail;
	}
	if (message != NULL) {
		rc = tau_ai_message_copy(&entry.message, message, err);
		if (rc != TAU_OK) {
			goto fail;
		}
		entry.has_message = true;
	}
	rc = ensure_capacity(session, 1, err);
	if (rc != TAU_OK) {
		goto fail;
	}
	session->entries[session->len] = entry;
	session->len++;
	inserted = true;
	if (set_string(&session->leaf_id, id, err) != TAU_OK) {
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		session->len--;
		inserted = false;
		free(session->leaf_id);
		session->leaf_id = entry.parent_id;
		entry.parent_id = NULL;
		goto fail;
	}
	rc = persist_entry(session, &session->entries[session->len - 1], err);
	if (rc != TAU_OK) {
		/*
		 * The entry is already part of the in-memory tree. Keep it there so
		 * freeing the session cannot double-free the same fields.
		 */
		goto fail;
	}
	if (out_id != NULL) {
		*out_id = result_id;
		result_id = NULL;
	}
	tau_str_free(&json);
	return TAU_OK;

fail:
	free(result_id);
	if (!inserted) {
		entry_free(&entry);
	}
	tau_str_free(&json);
	return rc;
}

int tau_session_new(const char *cwd, const char *path, tau_session **out, tau_err *err) {
	return tau_session_new_with_id(cwd, path, NULL, out, err);
}

int tau_session_new_with_id(const char *cwd, const char *path, const char *id,
							tau_session **out, tau_err *err) {
	tau_session *session;
	tau_str resolved_cwd;
	tau_str resolved_path;
	char uuid[37];
	int rc;

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null output");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	tau_str_init(&resolved_cwd);
	tau_str_init(&resolved_path);
	rc = resolve_cwd(cwd, &resolved_cwd, err);
	if (rc != TAU_OK) {
		goto done;
	}
	if (path != NULL) {
		rc = resolve_path(resolved_cwd.data, path, &resolved_path, err);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	session = (tau_session *)calloc(1, sizeof(*session));
	if (session == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory creating session");
		rc = TAU_ERR_NOMEM;
		goto done;
	}
	if (id != NULL) {
		if (!valid_session_id(id)) {
			tau_err_set(err, TAU_ERR_INVALID, "session", "invalid session id");
			free(session);
			rc = TAU_ERR_INVALID;
			goto done;
		}
		session->id = dup_cstr(id, err);
	} else {
		rc = tau_uuid_v4_string(uuid, err);
		if (rc != TAU_OK) {
			free(session);
			goto done;
		}
		session->id = dup_cstr(uuid, err);
	}
	session->cwd = dup_cstr(resolved_cwd.data, err);
	session->path = path != NULL ? dup_cstr(resolved_path.data, err) : NULL;
	session->version = TAU_SESSION_VERSION;
	session->timestamp = (char *)malloc(64);
	if (session->id == NULL || session->cwd == NULL || session->timestamp == NULL ||
		(path != NULL && session->path == NULL)) {
		tau_session_free(session);
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		goto done;
	}
	timestamp_now(session->timestamp);
	if (session->path != NULL) {
		tau_str parent;
		tau_str_init(&parent);
		rc = tau_path_dirname(session->path, &parent, err);
		if (rc == TAU_OK && parent.data != NULL && parent.data[0] != '\0') {
			rc = tau_fs_mkdir_p_mode(parent.data, 0700, err);
		}
		tau_str_free(&parent);
		if (rc != TAU_OK) {
			tau_session_free(session);
			goto done;
		}
	}
	*out = session;
	rc = TAU_OK;
done:
	tau_str_free(&resolved_cwd);
	tau_str_free(&resolved_path);
	return rc;
}

static tau_ai_role parse_role(const char *role) {
	if (role == NULL) {
		return TAU_AI_ROLE_USER;
	}
	if (strcmp(role, "system") == 0) {
		return TAU_AI_ROLE_SYSTEM;
	}
	if (strcmp(role, "assistant") == 0) {
		return TAU_AI_ROLE_ASSISTANT;
	}
	if (strcmp(role, "toolResult") == 0) {
		return TAU_AI_ROLE_TOOL_RESULT;
	}
	return TAU_AI_ROLE_USER;
}

static tau_ai_stop_reason parse_stop_reason(const char *reason) {
	if (reason == NULL) {
		return TAU_AI_STOP_STOP;
	}
	if (strcmp(reason, "pending") == 0) {
		return TAU_AI_STOP_PENDING;
	}
	if (strcmp(reason, "length") == 0) {
		return TAU_AI_STOP_LENGTH;
	}
	if (strcmp(reason, "toolUse") == 0) {
		return TAU_AI_STOP_TOOL_USE;
	}
	if (strcmp(reason, "error") == 0) {
		return TAU_AI_STOP_ERROR;
	}
	if (strcmp(reason, "aborted") == 0) {
		return TAU_AI_STOP_ABORTED;
	}
	return TAU_AI_STOP_STOP;
}

static int64_t val_int(yyjson_val *obj, const char *key, int64_t fallback) {
	yyjson_val *value = obj != NULL && yyjson_is_obj(obj) ? yyjson_obj_get(obj, key) : NULL;

	if (value == NULL) {
		return fallback;
	}
	if (yyjson_is_int(value)) {
		return yyjson_get_sint(value);
	}
	if (yyjson_is_real(value)) {
		return (int64_t)yyjson_get_real(value);
	}
	return fallback;
}

static double val_real(yyjson_val *obj, const char *key, double fallback) {
	yyjson_val *value = obj != NULL && yyjson_is_obj(obj) ? yyjson_obj_get(obj, key) : NULL;

	if (value == NULL) {
		return fallback;
	}
	if (yyjson_is_real(value)) {
		return yyjson_get_real(value);
	}
	if (yyjson_is_int(value)) {
		return (double)yyjson_get_sint(value);
	}
	return fallback;
}

static const char *val_str(yyjson_val *obj, const char *key) {
	yyjson_val *value = obj != NULL && yyjson_is_obj(obj) ? yyjson_obj_get(obj, key) : NULL;

	if (value == NULL || !yyjson_is_str(value)) {
		return NULL;
	}
	return yyjson_get_str(value);
}

static bool val_bool(yyjson_val *obj, const char *key, bool fallback) {
	yyjson_val *value = obj != NULL && yyjson_is_obj(obj) ? yyjson_obj_get(obj, key) : NULL;

	if (value == NULL || !yyjson_is_bool(value)) {
		return fallback;
	}
	return yyjson_get_bool(value);
}

static char *json_value_to_cstr(yyjson_val *value, tau_err *err) {
	char *text;
	size_t len = 0;

	if (value == NULL) {
		return NULL;
	}
	text = yyjson_val_write(value, YYJSON_WRITE_NOFLAG, &len);
	if (text == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory copying JSON value");
	}
	return text;
}

static void parse_usage(yyjson_val *obj, tau_ai_usage *usage) {
	yyjson_val *cost;

	if (obj == NULL || !yyjson_is_obj(obj)) {
		return;
	}
	usage->input = (uint64_t)val_int(obj, "input", 0);
	usage->output = (uint64_t)val_int(obj, "output", 0);
	usage->cache_read = (uint64_t)val_int(obj, "cacheRead", 0);
	usage->cache_write = (uint64_t)val_int(obj, "cacheWrite", 0);
	cost = yyjson_obj_get(obj, "cost");
	if (cost != NULL && yyjson_is_obj(cost)) {
		usage->cost_input = val_real(cost, "input", 0.0);
		usage->cost_output = val_real(cost, "output", 0.0);
		usage->cost_cache_read = val_real(cost, "cacheRead", 0.0);
		usage->cost_cache_write = val_real(cost, "cacheWrite", 0.0);
		usage->cost_total = val_real(cost, "total", 0.0);
	}
}

static int parse_image(yyjson_val *item, tau_ai_content *content, tau_err *err) {
	const char *data = val_str(item, "data");
	const char *mime = val_str(item, "mimeType");
	tau_buf decoded;
	int rc;

	if (data == NULL) {
		return TAU_OK;
	}
	tau_buf_init(&decoded);
	rc = tau_base64_decode(data, strlen(data), &decoded, err);
	if (rc == TAU_OK) {
		rc = tau_ai_content_set_image(content, mime != NULL ? mime : "application/octet-stream",
									  decoded.data, decoded.len, err);
	}
	tau_buf_free(&decoded);
	return rc;
}

static int parse_content_item(yyjson_val *item, tau_ai_message *message, tau_err *err) {
	const char *type;
	tau_ai_content *content;

	if (item == NULL || !yyjson_is_obj(item)) {
		return TAU_OK;
	}
	type = val_str(item, "type");
	if (type == NULL) {
		return TAU_OK;
	}
	if (strcmp(type, "text") == 0) {
		const char *text = val_str(item, "text");

		content = tau_ai_message_add(message, TAU_AI_CONTENT_TEXT, err);
		if (content == NULL) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		return tau_ai_content_set_text(content, text != NULL ? text : "",
									   text != NULL ? strlen(text) : 0, err);
	}
	if (strcmp(type, "thinking") == 0) {
		const char *text = val_str(item, "thinking");
		const char *signature = val_str(item, "thinkingSignature");

		content = tau_ai_message_add(message, TAU_AI_CONTENT_THINKING, err);
		if (content == NULL) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		return tau_ai_content_set_thinking(content, text != NULL ? text : "",
										   text != NULL ? strlen(text) : 0, signature, err);
	}
	if (strcmp(type, "image") == 0) {
		content = tau_ai_message_add(message, TAU_AI_CONTENT_IMAGE, err);
		if (content == NULL) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		return parse_image(item, content, err);
	}
	if (strcmp(type, "toolCall") == 0) {
		yyjson_val *arguments = yyjson_obj_get(item, "arguments");
		const char *id = val_str(item, "id");
		const char *name = val_str(item, "name");
		char *args_text = NULL;
		size_t args_len = 0;
		int rc;

		if (arguments != NULL) {
			args_text = yyjson_val_write(arguments, YYJSON_WRITE_NOFLAG, &args_len);
		}
		content = tau_ai_message_add(message, TAU_AI_CONTENT_TOOL_CALL, err);
		if (content == NULL) {
			free(args_text);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		rc = tau_ai_content_set_tool_call(content, id != NULL ? id : "",
										 name != NULL ? name : "",
										 args_text != NULL ? args_text : "{}", err);
		free(args_text);
		return rc;
	}
	return TAU_OK;
}

static int parse_message_content(yyjson_val *content, tau_ai_message *message, tau_err *err) {
	size_t i;
	size_t len;

	if (content == NULL) {
		return TAU_OK;
	}
	if (yyjson_is_str(content)) {
		tau_ai_content *part = tau_ai_message_add(message, TAU_AI_CONTENT_TEXT, err);

		if (part == NULL) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		return tau_ai_content_set_text(part, yyjson_get_str(content),
									   yyjson_get_len(content), err);
	}
	if (!yyjson_is_arr(content)) {
		return TAU_OK;
	}
	len = yyjson_arr_size(content);
	for (i = 0; i < len; i++) {
		int rc = parse_content_item(yyjson_arr_get(content, i), message, err);

		if (rc != TAU_OK) {
			return rc;
		}
	}
	return TAU_OK;
}

static int parse_tool_result_content(yyjson_val *content, tau_ai_message *message,
									 const char *call_id, const char *tool_name, bool is_error,
									 tau_err *err) {
	tau_ai_content *result;
	tau_str text;
	size_t i;
	size_t len;
	int rc;

	tau_str_init(&text);
	if (content != NULL && yyjson_is_str(content)) {
		rc = tau_str_append(&text, yyjson_get_str(content), yyjson_get_len(content), err);
		if (rc != TAU_OK) {
			tau_str_free(&text);
			return rc;
		}
	} else if (content != NULL && yyjson_is_arr(content)) {
		len = yyjson_arr_size(content);
		for (i = 0; i < len; i++) {
			yyjson_val *item = yyjson_arr_get(content, i);
			const char *type = val_str(item, "type");

			if (type != NULL && strcmp(type, "text") == 0) {
				const char *part = val_str(item, "text");

				if (part != NULL) {
					rc = tau_str_append(&text, part, strlen(part), err);
					if (rc != TAU_OK) {
						tau_str_free(&text);
						return rc;
					}
				}
			}
		}
	}
	result = tau_ai_message_add(message, TAU_AI_CONTENT_TOOL_RESULT, err);
	if (result == NULL) {
		tau_str_free(&text);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	rc = tau_ai_content_set_tool_result(result, call_id != NULL ? call_id : "",
										tool_name != NULL ? tool_name : "",
										text.data != NULL ? text.data : "", text.len, is_error,
										err);
	tau_str_free(&text);
	if (rc != TAU_OK || content == NULL || !yyjson_is_arr(content)) {
		return rc;
	}
	len = yyjson_arr_size(content);
	for (i = 0; i < len; i++) {
		yyjson_val *item = yyjson_arr_get(content, i);
		const char *type = val_str(item, "type");

		if (type != NULL && strcmp(type, "image") == 0) {
			tau_ai_content *part = tau_ai_content_add_part(result, TAU_AI_CONTENT_IMAGE, err);

			if (part == NULL) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
			rc = parse_image(item, part, err);
			if (rc != TAU_OK) {
				return rc;
			}
		}
	}
	return TAU_OK;
}

static int parse_message(yyjson_val *root, tau_ai_message *out, tau_err *err) {
	const char *role_text;
	const char *provider;
	const char *model;
	yyjson_val *content;
	int64_t timestamp;

	if (root == NULL || !yyjson_is_obj(root)) {
		tau_err_set(err, TAU_ERR_PARSE, "session", "message is not an object");
		return TAU_ERR_PARSE;
	}
	role_text = val_str(root, "role");
	timestamp = val_int(root, "timestamp", 0);
	tau_ai_message_init(out, parse_role(role_text), timestamp);
	content = yyjson_obj_get(root, "content");
	if (out->role == TAU_AI_ROLE_TOOL_RESULT) {
		const char *call_id = val_str(root, "toolCallId");
		const char *tool_name = val_str(root, "toolName");
		bool is_error = val_bool(root, "isError", false);
		int rc = parse_tool_result_content(content, out, call_id, tool_name, is_error, err);

		if (rc != TAU_OK) {
			tau_ai_message_free(out);
			return rc;
		}
		parse_usage(yyjson_obj_get(root, "usage"), &out->usage);
	} else {
		int rc = parse_message_content(content, out, err);

		if (rc != TAU_OK) {
			tau_ai_message_free(out);
			return rc;
		}
	}
	if (out->role == TAU_AI_ROLE_ASSISTANT) {
		int rc;

		provider = val_str(root, "provider");
		model = val_str(root, "model");
		rc = tau_ai_message_set_meta(out, provider, model, err);
		if (rc != TAU_OK) {
			tau_ai_message_free(out);
			return rc;
		}
		out->stop_reason = parse_stop_reason(val_str(root, "stopReason"));
		parse_usage(yyjson_obj_get(root, "usage"), &out->usage);
		if (val_str(root, "responseId") != NULL) {
			rc = tau_ai_message_set_response_id(out, val_str(root, "responseId"), err);
			if (rc != TAU_OK) {
				tau_ai_message_free(out);
				return rc;
			}
		}
		if (val_str(root, "errorMessage") != NULL) {
			rc = tau_ai_message_set_error(out, val_str(root, "errorMessage"), err);
			if (rc != TAU_OK) {
				tau_ai_message_free(out);
				return rc;
			}
		}
	} else if (out->role == TAU_AI_ROLE_TOOL_RESULT) {
		parse_usage(yyjson_obj_get(root, "usage"), &out->usage);
	}
	return TAU_OK;
}

static int parse_bash_execution_message(yyjson_val *message, session_entry *entry,
										tau_err *err) {
	const char *command = val_str(message, "command");
	const char *output = val_str(message, "output");
	const char *full_path = val_str(message, "fullOutputPath");
	yyjson_val *exit_code = yyjson_obj_get(message, "exitCode");

	entry->has_bash_execution = true;
	entry->bash_command = dup_cstr(command, err);
	entry->bash_output = dup_cstr(output, err);
	entry->bash_output_len = output != NULL ? strlen(output) : 0;
	entry->bash_full_output_path = dup_cstr(full_path, err);
	if (exit_code != NULL && yyjson_is_int(exit_code)) {
		entry->bash_exit_code = (int)yyjson_get_sint(exit_code);
		entry->bash_has_exit_code = true;
	}
	entry->bash_cancelled = val_bool(message, "cancelled", false);
	entry->bash_truncated = val_bool(message, "truncated", false);
	entry->bash_exclude_from_context = val_bool(message, "excludeFromContext", false);
	entry->bash_timestamp = val_int(message, "timestamp", 0);
	if ((command != NULL && entry->bash_command == NULL) ||
		(output != NULL && entry->bash_output == NULL) ||
		(full_path != NULL && entry->bash_full_output_path == NULL)) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int parse_entry(tau_session *session, yyjson_val *root, const char *line, tau_err *err) {
	const char *type;
	const char *id;
	const char *parent;
	const char *timestamp;
	session_entry entry;
	int rc;

	if (root == NULL || !yyjson_is_obj(root)) {
		return TAU_OK;
	}
	type = val_str(root, "type");
	id = val_str(root, "id");
	if (type == NULL || id == NULL) {
		return TAU_OK;
	}
	parent = val_str(root, "parentId");
	timestamp = val_str(root, "timestamp");
	memset(&entry, 0, sizeof(entry));
	entry.type = dup_cstr(type, err);
	entry.id = dup_cstr(id, err);
	entry.parent_id = parent != NULL ? dup_cstr(parent, err) : NULL;
	entry.timestamp = dup_cstr(timestamp, err);
	entry.timestamp_ms = parse_iso_millis(timestamp);
	entry.json = dup_cstr(line, err);
	if (entry.type == NULL || entry.id == NULL || entry.timestamp == NULL || entry.json == NULL ||
		(parent != NULL && entry.parent_id == NULL)) {
		entry_free(&entry);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (strcmp(type, "message") == 0) {
		yyjson_val *message = yyjson_obj_get(root, "message");
		const char *role = message != NULL ? val_str(message, "role") : NULL;

		if (role != NULL && strcmp(role, "bashExecution") == 0) {
			rc = parse_bash_execution_message(message, &entry, err);
			if (rc != TAU_OK) {
				entry_free(&entry);
				return rc;
			}
		} else {
			rc = parse_message(message, &entry.message, err);
			if (rc != TAU_OK) {
				entry_free(&entry);
				return TAU_OK;
			}
			entry.has_message = true;
		}
	} else if (strcmp(type, "compaction") == 0) {
		const char *summary = val_str(root, "summary");
		const char *first_kept = val_str(root, "firstKeptEntryId");
		int64_t tokens_before = val_int(root, "tokensBefore", 0);
		yyjson_val *usage = yyjson_obj_get(root, "usage");

		entry.summary = dup_cstr(summary, err);
		entry.first_kept_entry_id = dup_cstr(first_kept, err);
		entry.tokens_before = tokens_before > 0 ? (uint64_t)tokens_before : 0;
		if (usage != NULL && yyjson_is_obj(usage)) {
			parse_usage(usage, &entry.usage);
			entry.has_usage = true;
		}
		if ((summary != NULL && entry.summary == NULL) ||
			(first_kept != NULL && entry.first_kept_entry_id == NULL)) {
			entry_free(&entry);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	} else if (strcmp(type, "session_info") == 0) {
		const char *name = val_str(root, "name");
		tau_err name_err;

		tau_err_clear(&name_err);
		entry.name = dup_trimmed(name, &name_err);
		if (name != NULL && entry.name == NULL && name_err.code != TAU_OK) {
			entry_free(&entry);
			return name_err.code;
		}
	} else if (strcmp(type, "branch_summary") == 0) {
		const char *summary = val_str(root, "summary");
		const char *from_id = val_str(root, "fromId");
		yyjson_val *details = yyjson_obj_get(root, "details");
		yyjson_val *usage = yyjson_obj_get(root, "usage");

		entry.summary = dup_cstr(summary, err);
		entry.branch_from_id = dup_cstr(from_id, err);
		entry.details_json = json_value_to_cstr(details, err);
		if (usage != NULL && yyjson_is_obj(usage)) {
			parse_usage(usage, &entry.usage);
			entry.has_usage = true;
		}
		if ((summary != NULL && entry.summary == NULL) ||
			(from_id != NULL && entry.branch_from_id == NULL) ||
			(details != NULL && entry.details_json == NULL)) {
			entry_free(&entry);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	} else if (strcmp(type, "custom_message") == 0) {
		const char *custom_type = val_str(root, "customType");
		yyjson_val *content = yyjson_obj_get(root, "content");
		yyjson_val *details = yyjson_obj_get(root, "details");

		entry.custom_type = dup_cstr(custom_type, err);
		entry.custom_content_json =
			content != NULL ? json_value_to_cstr(content, err) : dup_cstr("[]", err);
		entry.custom_display = val_bool(root, "display", false);
		entry.details_json = json_value_to_cstr(details, err);
		if ((custom_type != NULL && entry.custom_type == NULL) ||
			entry.custom_content_json == NULL ||
			(details != NULL && entry.details_json == NULL)) {
			entry_free(&entry);
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	} else if (strcmp(type, "usage") == 0) {
		yyjson_val *usage = yyjson_obj_get(root, "usage");

		if (usage != NULL && yyjson_is_obj(usage)) {
			parse_usage(usage, &entry.usage);
			entry.has_usage = true;
		}
	}
	rc = ensure_capacity(session, 1, err);
	if (rc != TAU_OK) {
		entry_free(&entry);
		return rc;
	}
	session->entries[session->len] = entry;
	session->len++;
	if (strcmp(type, "session_info") == 0) {
		rc = set_string(&session->name, session->entries[session->len - 1].name, err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	if (set_string(&session->leaf_id, id, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int generate_short_id(char **ids, size_t count, char out[37], tau_err *err) {
	char uuid[37];
	int attempt;

	for (attempt = 0; attempt < 100; attempt++) {
		bool used = false;
		size_t i;

		if (tau_uuid_v4_string(uuid, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_IO;
		}
		memcpy(out, uuid, 8);
		out[8] = '\0';
		for (i = 0; i < count; i++) {
			if (ids[i] != NULL && strcmp(ids[i], out) == 0) {
				used = true;
				break;
			}
		}
		if (!used) {
			return TAU_OK;
		}
	}
	if (tau_uuid_v4_string(uuid, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_IO;
	}
	memcpy(out, uuid, sizeof(uuid));
	return TAU_OK;
}

/*
 * Upgrade v1/v2 JSONL files in place, mirroring pi's migrateV1ToV2 and
 * migrateV2ToV3. v1 entries get short IDs and a parent chain; v1 compaction
 * indexes become entry IDs; v2 hookMessage roles become custom. The header is
 * left at version 3 and the file is rewritten once all lines parse.
 */
static int migrate_session_file(const char *path, tau_err *err) {
	tau_buf data;
	tau_str out;
	char **lines = NULL;
	yyjson_doc **docs = NULL;
	char **ids = NULL;
	char *cursor;
	char *end;
	size_t count = 0;
	size_t index = 0;
	size_t header_index = 0;
	size_t i;
	int64_t version = 1;
	bool header_found = false;
	int rc;

	tau_buf_init(&data);
	tau_str_init(&out);
	rc = tau_fs_read_file(path, &data, err);
	if (rc != TAU_OK) {
		goto done;
	}
	if (data.len == 0) {
		rc = TAU_OK;
		goto done;
	}

	cursor = (char *)data.data;
	end = cursor + data.len;
	while (cursor < end) {
		char *newline = memchr(cursor, '\n', (size_t)(end - cursor));
		char *line_end = newline != NULL ? newline : end;
		char *trim = cursor;
		char *trim_end = line_end;

		while (trim < trim_end && (*trim == ' ' || *trim == '\t' || *trim == '\r')) {
			trim++;
		}
		while (trim_end > trim &&
			   (trim_end[-1] == ' ' || trim_end[-1] == '\t' || trim_end[-1] == '\r')) {
			trim_end--;
		}
		if (trim_end > trim) {
			count++;
		}
		if (newline == NULL) {
			break;
		}
		cursor = newline + 1;
	}
	if (count == 0) {
		rc = TAU_OK;
		goto done;
	}
	lines = (char **)calloc(count, sizeof(*lines));
	docs = (yyjson_doc **)calloc(count, sizeof(*docs));
	if (lines == NULL || docs == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory migrating session");
		rc = TAU_ERR_NOMEM;
		goto done;
	}

	cursor = (char *)data.data;
	end = cursor + data.len;
	while (cursor < end) {
		char *newline = memchr(cursor, '\n', (size_t)(end - cursor));
		char *line_end = newline != NULL ? newline : end;
		char *trim = cursor;
		char *trim_end = line_end;
		size_t line_len;

		while (trim < trim_end && (*trim == ' ' || *trim == '\t' || *trim == '\r')) {
			trim++;
		}
		while (trim_end > trim &&
			   (trim_end[-1] == ' ' || trim_end[-1] == '\t' || trim_end[-1] == '\r')) {
			trim_end--;
		}
		line_len = (size_t)(trim_end - trim);
		if (line_len != 0) {
			lines[index] = (char *)malloc(line_len + 1);
			if (lines[index] == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "session",
							"out of memory migrating session");
				rc = TAU_ERR_NOMEM;
				goto done;
			}
			memcpy(lines[index], trim, line_len);
			lines[index][line_len] = '\0';
			docs[index] = yyjson_read(lines[index], line_len, YYJSON_READ_NOFLAG);
			if (docs[index] == NULL) {
				/* Leave malformed files to the normal loader. */
				rc = TAU_OK;
				goto done;
			}
			index++;
		}
		if (newline == NULL) {
			break;
		}
		cursor = newline + 1;
	}
	count = index;

	for (i = 0; i < count; i++) {
		yyjson_val *root = yyjson_doc_get_root(docs[i]);
		const char *type = val_str(root, "type");

		if (type != NULL && strcmp(type, "session") == 0) {
			header_found = true;
			header_index = i;
			version = val_int(root, "version", 1);
			break;
		}
	}
	if (!header_found || version >= TAU_SESSION_VERSION || version < 1) {
		rc = TAU_OK;
		goto done;
	}

	ids = (char **)calloc(count, sizeof(*ids));
	if (ids == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory migrating session");
		rc = TAU_ERR_NOMEM;
		goto done;
	}
	if (version < 2) {
		for (i = 0; i < count; i++) {
			char generated[37];

			if (i == header_index) {
				continue;
			}
			rc = generate_short_id(ids, count, generated, err);
			if (rc != TAU_OK) {
				goto done;
			}
			ids[i] = dup_cstr(generated, err);
			if (ids[i] == NULL) {
				rc = err != NULL ? err->code : TAU_ERR_NOMEM;
				goto done;
			}
		}
	}

	for (i = 0; i < count; i++) {
		yyjson_mut_doc *doc = yyjson_doc_mut_copy(docs[i], NULL);
		yyjson_mut_val *root;
		const char *type;

		if (doc == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory migrating session");
			rc = TAU_ERR_NOMEM;
			goto done;
		}
		root = yyjson_mut_doc_get_root(doc);
		type = yyjson_mut_get_str(yyjson_mut_obj_get(root, "type"));
		if (i == header_index) {
			yyjson_mut_obj_remove_str(root, "version");
			rc = add_int(doc, root, "version", TAU_SESSION_VERSION, err);
		} else {
			if (version < 2) {
				size_t parent_index = SIZE_MAX;
				size_t j;

				for (j = i; j > 0; j--) {
					if (ids[j - 1] != NULL) {
						parent_index = j - 1;
						break;
					}
				}
				yyjson_mut_obj_remove_str(root, "id");
				yyjson_mut_obj_remove_str(root, "parentId");
				rc = add_str(doc, root, "id", ids[i], err);
				if (rc == TAU_OK) {
					if (parent_index != SIZE_MAX) {
						rc = add_str(doc, root, "parentId", ids[parent_index], err);
					} else {
						rc = add_null(doc, root, "parentId", err);
					}
				}
			}
			if (rc == TAU_OK && type != NULL && strcmp(type, "compaction") == 0) {
				yyjson_mut_val *kept = yyjson_mut_obj_get(root, "firstKeptEntryIndex");

				if (kept != NULL && yyjson_mut_is_int(kept)) {
					int64_t target = (int64_t)yyjson_mut_get_int(kept);

					yyjson_mut_obj_remove_str(root, "firstKeptEntryIndex");
					if (target >= 0 && (uint64_t)target < count &&
						ids[target] != NULL) {
						yyjson_mut_obj_remove_str(root, "firstKeptEntryId");
						rc = add_str(doc, root, "firstKeptEntryId", ids[target], err);
					}
				}
			}
			if (rc == TAU_OK && type != NULL && strcmp(type, "message") == 0) {
				yyjson_mut_val *message = yyjson_mut_obj_get(root, "message");
				yyjson_mut_val *role = message != NULL && yyjson_mut_is_obj(message)
										   ? yyjson_mut_obj_get(message, "role")
										   : NULL;
				const char *role_text = role != NULL && yyjson_mut_is_str(role)
											? yyjson_mut_get_str(role)
											: NULL;

				if (role_text != NULL && strcmp(role_text, "hookMessage") == 0) {
					yyjson_mut_obj_remove_str(message, "role");
					rc = add_str(doc, message, "role", "custom", err);
				}
			}
		}
		if (rc == TAU_OK) {
			tau_str line;

			tau_str_init(&line);
			rc = serialize_doc(doc, &line, err);
			if (rc == TAU_OK) {
				rc = tau_str_append(&out, line.data, line.len, err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(&out, "\n", err);
			}
			tau_str_free(&line);
		}
		yyjson_mut_doc_free(doc);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	rc = tau_fs_write_file(path, out.data, out.len, err);

done:
	if (ids != NULL) {
		for (i = 0; i < count; i++) {
			free(ids[i]);
		}
		free(ids);
	}
	if (docs != NULL) {
		for (i = 0; i < count; i++) {
			if (docs[i] != NULL) {
				yyjson_doc_free(docs[i]);
			}
		}
		free(docs);
	}
	if (lines != NULL) {
		for (i = 0; i < count; i++) {
			free(lines[i]);
		}
		free(lines);
	}
	tau_str_free(&out);
	tau_buf_free(&data);
	return rc;
}

int tau_session_open(const char *path, tau_session **out, tau_err *err) {
	tau_session *session;
	tau_buf data;
	tau_str resolved;
	char *cursor;
	char *end;
	bool header_seen = false;
	int rc;

	if (path == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null path or output");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	tau_str_init(&resolved);
	{
		tau_str base;

		tau_str_init(&base);
		rc = resolve_cwd(NULL, &base, err);
		if (rc == TAU_OK) {
			rc = resolve_path(base.data, path, &resolved, err);
		}
		tau_str_free(&base);
	}
	if (rc != TAU_OK) {
		goto done;
	}
	session = (tau_session *)calloc(1, sizeof(*session));
	if (session == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory opening session");
		rc = TAU_ERR_NOMEM;
		goto done;
	}
	session->path = dup_cstr(resolved.data, err);
	if (session->path == NULL) {
		tau_session_free(session);
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		goto done;
	}
	rc = migrate_session_file(session->path, err);
	if (rc != TAU_OK) {
		tau_session_free(session);
		goto done;
	}
	tau_buf_init(&data);
	rc = tau_fs_read_file(session->path, &data, err);
	if (rc != TAU_OK) {
		tau_buf_free(&data);
		tau_session_free(session);
		goto done;
	}
	if (data.len == 0) {
		tau_err_set(err, TAU_ERR_PARSE, "session", "session file is empty");
		tau_buf_free(&data);
		tau_session_free(session);
		rc = TAU_ERR_PARSE;
		goto done;
	}
	cursor = (char *)data.data;
	end = cursor + data.len;
	while (cursor < end) {
		char *newline = memchr(cursor, '\n', (size_t)(end - cursor));
		char *line_end = newline != NULL ? newline : end;
		char *trim = cursor;
		char *trim_end = line_end;
		char *line = NULL;
		size_t line_len;

		while (trim < trim_end && (*trim == ' ' || *trim == '\t' || *trim == '\r')) {
			trim++;
		}
		while (trim_end > trim &&
			   (trim_end[-1] == ' ' || trim_end[-1] == '\t' || trim_end[-1] == '\r')) {
			trim_end--;
		}
		line_len = (size_t)(trim_end - trim);
		if (line_len != 0) {
			yyjson_doc *doc;

			line = (char *)malloc(line_len + 1);
			if (line == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory reading session");
				rc = TAU_ERR_NOMEM;
				break;
			}
			memcpy(line, trim, line_len);
			line[line_len] = '\0';
			doc = yyjson_read(line, line_len, YYJSON_READ_NOFLAG);
			if (doc != NULL) {
				yyjson_val *root = yyjson_doc_get_root(doc);
				const char *type = val_str(root, "type");

				if (type != NULL && strcmp(type, "session") == 0) {
					if (!header_seen) {
						const char *id = val_str(root, "id");
						int64_t version = val_int(root, "version", 1);

						if (id == NULL) {
							tau_err_set(err, TAU_ERR_PARSE, "session",
										"session header has no id");
							rc = TAU_ERR_PARSE;
						} else if (version != TAU_SESSION_VERSION) {
							tau_err_set(err, TAU_ERR_UNSUPPORTED, "session",
										"unsupported session version %lld",
										(long long)version);
							rc = TAU_ERR_UNSUPPORTED;
						} else {
							session->version = (int)version;
							session->id = dup_cstr(id, err);
							session->timestamp = dup_cstr(val_str(root, "timestamp"), err);
							session->cwd = dup_cstr(val_str(root, "cwd"), err);
							session->parent_session = dup_cstr(val_str(root, "parentSession"), err);
							if (session->id == NULL || session->timestamp == NULL ||
								session->cwd == NULL) {
								rc = err != NULL ? err->code : TAU_ERR_NOMEM;
							} else {
								header_seen = true;
							}
						}
					}
				} else if (header_seen) {
					rc = parse_entry(session, root, line, err);
				}
				yyjson_doc_free(doc);
			}
			free(line);
			if (rc != TAU_OK) {
				break;
			}
		}
		if (newline == NULL) {
			break;
		}
		cursor = newline + 1;
	}
	tau_buf_free(&data);
	if (rc != TAU_OK) {
		tau_session_free(session);
		goto done;
	}
	if (!header_seen) {
		tau_err_set(err, TAU_ERR_PARSE, "session", "session header not found");
		tau_session_free(session);
		rc = TAU_ERR_PARSE;
		goto done;
	}
	session->flushed = true;
	session->written = session->len;
	*out = session;
	rc = TAU_OK;
done:
	tau_str_free(&resolved);
	return rc;
}

void tau_session_free(tau_session *session) {
	size_t i;

	if (session == NULL) {
		return;
	}
	for (i = 0; i < session->len; i++) {
		entry_free(&session->entries[i]);
	}
	free(session->entries);
	free(session->id);
	free(session->timestamp);
	free(session->cwd);
	free(session->parent_session);
	free(session->name);
	free(session->path);
	free(session->leaf_id);
	free(session);
}

const char *tau_session_id(const tau_session *session) {
	return session != NULL ? session->id : NULL;
}

const char *tau_session_path(const tau_session *session) {
	return session != NULL ? session->path : NULL;
}

const char *tau_session_cwd(const tau_session *session) {
	return session != NULL ? session->cwd : NULL;
}

const char *tau_session_name(const tau_session *session) {
	return session != NULL ? session->name : NULL;
}

const char *tau_session_leaf_id(const tau_session *session) {
	return session != NULL ? session->leaf_id : NULL;
}

size_t tau_session_entry_count(const tau_session *session) {
	return session != NULL ? session->len : 0;
}

static int collect_branch_indices(const tau_session *session, const char *leaf_id,
								  size_t **out, size_t *out_len, tau_err *err) {
	size_t *path = NULL;
	size_t depth = 0;
	size_t current = SIZE_MAX;
	size_t i;
	const char *leaf;
	int rc = TAU_OK;

	if (session == NULL || out == NULL || out_len == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null session or output");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	*out_len = 0;
	leaf = leaf_id != NULL ? leaf_id : session->leaf_id;
	if (leaf == NULL) {
		return TAU_OK;
	}
	for (i = 0; i < session->len; i++) {
		if (strcmp(session->entries[i].id, leaf) == 0) {
			current = i;
			break;
		}
	}
	if (current == SIZE_MAX) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "entry %s not found", leaf);
		return TAU_ERR_INVALID;
	}
	path = (size_t *)malloc(session->len * sizeof(*path));
	if (path == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory walking session branch");
		return TAU_ERR_NOMEM;
	}
	for (;;) {
		const char *parent_id;

		if (depth >= session->len) {
			tau_err_set(err, TAU_ERR_STATE, "session", "cycle in session parent chain");
			rc = TAU_ERR_STATE;
			goto fail;
		}
		path[depth++] = current;
		parent_id = session->entries[current].parent_id;
		if (parent_id == NULL) {
			break;
		}
		current = SIZE_MAX;
		for (i = 0; i < session->len; i++) {
			if (strcmp(session->entries[i].id, parent_id) == 0) {
				current = i;
				break;
			}
		}
		if (current == SIZE_MAX) {
			tau_err_set(err, TAU_ERR_STATE, "session", "missing parent %s", parent_id);
			rc = TAU_ERR_STATE;
			goto fail;
		}
	}
	for (i = 0; i < depth / 2; i++) {
		size_t tmp = path[i];

		path[i] = path[depth - 1 - i];
		path[depth - 1 - i] = tmp;
	}
	*out = path;
	*out_len = depth;
	return TAU_OK;

fail:
	free(path);
	return rc;
}

int tau_session_branch_indices(const tau_session *session, size_t **out, size_t *out_len,
						   tau_err *err) {
	return collect_branch_indices(session, NULL, out, out_len, err);
}

static const char COMPACTION_SUMMARY_PREFIX[] =
	"The conversation history before this point was compacted into the following summary:\n\n"
	"<summary>\n";
static const char COMPACTION_SUMMARY_SUFFIX[] = "\n</summary>";
static const char BRANCH_SUMMARY_PREFIX[] =
	"The following is a summary of a branch that this conversation came back from:\n\n"
	"<summary>\n";
static const char BRANCH_SUMMARY_SUFFIX[] = "</summary>";

static bool branch_summary_has_text(const session_entry *entry) {
	return entry->summary != NULL && entry->summary[0] != '\0';
}

static int custom_message_to_ai(const session_entry *entry, tau_ai_message *out, tau_err *err) {
	yyjson_doc *doc;
	yyjson_val *root;
	int64_t timestamp = entry->timestamp_ms != 0 ? entry->timestamp_ms : (int64_t)tau_wall_ms();
	int rc;

	tau_ai_message_init(out, TAU_AI_ROLE_USER, timestamp);
	doc = yyjson_read(entry->custom_content_json != NULL ? entry->custom_content_json : "[]",
					  entry->custom_content_json != NULL ? strlen(entry->custom_content_json) : 2,
					  0);
	if (doc == NULL) {
		tau_ai_message_free(out);
		tau_err_set(err, TAU_ERR_PARSE, "session", "invalid custom message content");
		return TAU_ERR_PARSE;
	}
	root = yyjson_doc_get_root(doc);
	rc = parse_message_content(root, out, err);
	yyjson_doc_free(doc);
	if (rc != TAU_OK) {
		tau_ai_message_free(out);
	}
	return rc;
}

static int branch_summary_to_ai(const session_entry *entry, tau_ai_message *out, tau_err *err) {
	tau_str text;
	tau_ai_content *content;
	int64_t timestamp = entry->timestamp_ms != 0 ? entry->timestamp_ms : (int64_t)tau_wall_ms();
	int rc;

	tau_ai_message_init(out, TAU_AI_ROLE_USER, timestamp);
	tau_str_init(&text);
	rc = tau_str_append_cstr(&text, BRANCH_SUMMARY_PREFIX, err);
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&text, entry->summary != NULL ? entry->summary : "", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&text, BRANCH_SUMMARY_SUFFIX, err);
	}
	if (rc == TAU_OK) {
		content = tau_ai_message_add(out, TAU_AI_CONTENT_TEXT, err);
		if (content == NULL) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		} else {
			rc = tau_ai_content_set_text(content, text.data, text.len, err);
		}
	}
	tau_str_free(&text);
	if (rc != TAU_OK) {
		tau_ai_message_free(out);
	}
	return rc;
}

static int bash_execution_to_text(const session_entry *entry, tau_str *out, tau_err *err) {
	const char *command = entry->bash_command != NULL ? entry->bash_command : "";
	const char *output = entry->bash_output != NULL ? entry->bash_output : "";
	int rc;

	rc = tau_str_appendf(out, err, "Ran `%s`\n", command);
	if (rc != TAU_OK) {
		return rc;
	}
	if (entry->bash_output_len != 0) {
		rc = tau_str_appendf(out, err, "```\n%s\n```", output);
	} else {
		rc = tau_str_append_cstr(out, "(no output)", err);
	}
	if (rc != TAU_OK) {
		return rc;
	}
	if (entry->bash_cancelled) {
		rc = tau_str_append_cstr(out, "\n\n(command cancelled)", err);
	} else if (entry->bash_has_exit_code && entry->bash_exit_code != 0) {
		rc = tau_str_appendf(out, err, "\n\nCommand exited with code %d",
							 entry->bash_exit_code);
	}
	if (rc != TAU_OK) {
		return rc;
	}
	if (entry->bash_truncated && entry->bash_full_output_path != NULL) {
		rc = tau_str_appendf(out, err, "\n\n[Output truncated. Full output: %s]",
							 entry->bash_full_output_path);
	}
	return rc;
}

int tau_session_active_messages(const tau_session *session, tau_ai_message **out,
								size_t *out_len, tau_err *err) {
	size_t *path = NULL;
	tau_ai_message *messages = NULL;
	size_t depth = 0;
	size_t message_count = 0;
	size_t i;
	int rc;

	if (session == NULL || out == NULL || out_len == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null session or output");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	*out_len = 0;
	rc = collect_branch_indices(session, NULL, &path, &depth, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (depth == 0) {
		free(path);
		return TAU_OK;
	}
	messages = (tau_ai_message *)calloc(depth + 1, sizeof(*messages));
	if (messages == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory collecting session messages");
		free(path);
		return TAU_ERR_NOMEM;
	}
	{
		size_t latest_compaction = SIZE_MAX;
		size_t start = 0;

		for (i = 0; i < depth; i++) {
			if (session->entries[path[i]].type != NULL &&
				strcmp(session->entries[path[i]].type, "compaction") == 0) {
				latest_compaction = i;
			}
		}
		if (latest_compaction != SIZE_MAX) {
			const char *first_kept =
				session->entries[path[latest_compaction]].first_kept_entry_id;

			start = latest_compaction + 1;
			if (first_kept != NULL) {
				for (i = 0; i < latest_compaction; i++) {
					const char *id = session->entries[path[i]].id;

					if (id != NULL && strcmp(id, first_kept) == 0) {
						start = i;
						break;
					}
				}
			}
			{
				tau_str summary;
				tau_ai_content *content;
				const char *text =
					session->entries[path[latest_compaction]].summary;

				tau_str_init(&summary);
				rc = tau_str_append_cstr(&summary, COMPACTION_SUMMARY_PREFIX, err);
				if (rc == TAU_OK) {
					rc = tau_str_append_cstr(&summary, text != NULL ? text : "", err);
				}
				if (rc == TAU_OK) {
					rc = tau_str_append_cstr(&summary, COMPACTION_SUMMARY_SUFFIX, err);
				}
				if (rc == TAU_OK) {
					tau_ai_message_init(&messages[0], TAU_AI_ROLE_USER,
										(int64_t)tau_wall_ms());
					content = tau_ai_message_add(&messages[0], TAU_AI_CONTENT_TEXT, err);
					if (content == NULL) {
						rc = err != NULL ? err->code : TAU_ERR_NOMEM;
					} else {
						rc = tau_ai_content_set_text(content, summary.data, summary.len, err);
					}
					if (rc == TAU_OK) {
						message_count = 1;
					}
				}
				tau_str_free(&summary);
				if (rc != TAU_OK) {
					goto fail;
				}
			}
		}
		for (i = start; i < depth; i++) {
			const session_entry *entry = &session->entries[path[i]];

			if (latest_compaction != SIZE_MAX && i == latest_compaction) {
				continue;
			}
			if (entry->type != NULL && strcmp(entry->type, "compaction") == 0) {
				continue;
			}
			if (entry->has_bash_execution) {
				tau_str text;
				tau_ai_content *content;

				if (entry->bash_exclude_from_context) {
					continue;
				}
				tau_str_init(&text);
				rc = bash_execution_to_text(entry, &text, err);
				if (rc == TAU_OK) {
					tau_ai_message_init(&messages[message_count], TAU_AI_ROLE_USER,
										entry->bash_timestamp != 0
											? entry->bash_timestamp
											: (int64_t)tau_wall_ms());
					message_count++;
					content = tau_ai_message_add(&messages[message_count - 1],
												 TAU_AI_CONTENT_TEXT, err);
					if (content == NULL) {
						rc = err != NULL ? err->code : TAU_ERR_NOMEM;
					} else {
						rc = tau_ai_content_set_text(content, text.data, text.len, err);
					}
				}
				tau_str_free(&text);
				if (rc != TAU_OK) {
					goto fail;
				}
				continue;
			}
			if (entry->type != NULL && strcmp(entry->type, "custom_message") == 0) {
				rc = custom_message_to_ai(entry, &messages[message_count], err);
				if (rc != TAU_OK) {
					goto fail;
				}
				message_count++;
				continue;
			}
			if (entry->type != NULL && strcmp(entry->type, "branch_summary") == 0 &&
				branch_summary_has_text(entry)) {
				rc = branch_summary_to_ai(entry, &messages[message_count], err);
				if (rc != TAU_OK) {
					goto fail;
				}
				message_count++;
				continue;
			}
			if (entry->has_message) {
				rc = tau_ai_message_copy(&messages[message_count], &entry->message, err);
				if (rc != TAU_OK) {
					goto fail;
				}
				message_count++;
			}
		}
	}
	if (message_count == 0) {
		free(messages);
		messages = NULL;
	}
	*out = messages;
	*out_len = message_count;
	free(path);
	return TAU_OK;

fail:
	for (i = 0; i < message_count; i++) {
		tau_ai_message_free(&messages[i]);
	}
	free(messages);
	free(path);
	return rc;
}

void tau_session_active_messages_free(tau_ai_message *messages, size_t len) {
	size_t i;

	if (messages == NULL) {
		return;
	}
	for (i = 0; i < len; i++) {
		tau_ai_message_free(&messages[i]);
	}
	free(messages);
}

static int append_raw_message(yyjson_mut_doc *doc, yyjson_mut_val *array, const char *json,
							  tau_err *err) {
	yyjson_doc *parsed;
	yyjson_val *message;
	char *raw;
	size_t raw_len = 0;
	yyjson_mut_val *value;
	int rc = TAU_OK;

	parsed = yyjson_read(json, strlen(json), 0);
	if (parsed == NULL) {
		tau_err_set(err, TAU_ERR_PARSE, "session", "failed to parse stored message");
		return TAU_ERR_PARSE;
	}
	message = yyjson_obj_get(yyjson_doc_get_root(parsed), "message");
	if (message == NULL || !yyjson_is_obj(message)) {
		yyjson_doc_free(parsed);
		tau_err_set(err, TAU_ERR_PARSE, "session", "stored message is missing");
		return TAU_ERR_PARSE;
	}
	raw = yyjson_val_write(message, YYJSON_WRITE_NOFLAG, &raw_len);
	yyjson_doc_free(parsed);
	if (raw == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "session", "failed to serialize stored message");
		return TAU_ERR_JSON;
	}
	value = yyjson_mut_rawncpy(doc, raw, raw_len);
	free(raw);
	if (value == NULL || !yyjson_mut_arr_append(array, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building messages");
		rc = TAU_ERR_NOMEM;
	}
	return rc;
}

static int add_raw_json(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key,
						const char *json, tau_err *err) {
	yyjson_mut_val *value;

	if (json == NULL) {
		return TAU_OK;
	}
	value = yyjson_mut_rawncpy(doc, json, strlen(json));
	if (value == NULL || !yyjson_mut_obj_add_val(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building messages");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int append_compaction_summary_json(yyjson_mut_doc *doc, yyjson_mut_val *array,
										  const session_entry *entry, tau_err *err) {
	yyjson_mut_val *obj = yyjson_mut_obj(doc);

	if (obj == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building messages");
		return TAU_ERR_NOMEM;
	}
	if (add_str(doc, obj, "role", "compactionSummary", err) != TAU_OK ||
		add_str(doc, obj, "summary", entry->summary != NULL ? entry->summary : "", err) !=
			TAU_OK ||
		add_int(doc, obj, "tokensBefore", (int64_t)entry->tokens_before, err) != TAU_OK ||
		add_int(doc, obj, "timestamp", entry->timestamp_ms, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (!yyjson_mut_arr_append(array, obj)) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building messages");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int append_custom_message_json(yyjson_mut_doc *doc, yyjson_mut_val *array,
									  const session_entry *entry, tau_err *err) {
	yyjson_mut_val *obj = yyjson_mut_obj(doc);

	if (obj == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building messages");
		return TAU_ERR_NOMEM;
	}
	if (add_str(doc, obj, "role", "custom", err) != TAU_OK ||
		add_str(doc, obj, "customType",
				entry->custom_type != NULL ? entry->custom_type : "", err) != TAU_OK ||
		add_bool(doc, obj, "display", entry->custom_display, err) != TAU_OK ||
		add_int(doc, obj, "timestamp", entry->timestamp_ms, err) != TAU_OK ||
		add_raw_json(doc, obj, "content",
					 entry->custom_content_json != NULL ? entry->custom_content_json : "[]",
					 err) != TAU_OK ||
		add_raw_json(doc, obj, "details", entry->details_json, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (!yyjson_mut_arr_append(array, obj)) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building messages");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int append_branch_summary_json(yyjson_mut_doc *doc, yyjson_mut_val *array,
									  const session_entry *entry, tau_err *err) {
	yyjson_mut_val *obj = yyjson_mut_obj(doc);

	if (obj == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building messages");
		return TAU_ERR_NOMEM;
	}
	if (add_str(doc, obj, "role", "branchSummary", err) != TAU_OK ||
		add_str(doc, obj, "summary", entry->summary != NULL ? entry->summary : "", err) !=
			TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (entry->branch_from_id != NULL) {
		if (add_str(doc, obj, "fromId", entry->branch_from_id, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	} else if (add_null(doc, obj, "fromId", err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (add_int(doc, obj, "timestamp", entry->timestamp_ms, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	if (!yyjson_mut_arr_append(array, obj)) {
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building messages");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

int tau_session_active_messages_json(const tau_session *session, tau_str *out, tau_err *err) {
	size_t *path = NULL;
	size_t depth = 0;
	size_t i;
	size_t latest_compaction = SIZE_MAX;
	size_t start = 0;
	yyjson_mut_doc *doc = NULL;
	yyjson_mut_val *array;
	char *json;
	size_t json_len = 0;
	int rc;

	if (session == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null session or output");
		return TAU_ERR_INVALID;
	}
	rc = collect_branch_indices(session, NULL, &path, &depth, err);
	if (rc != TAU_OK) {
		return rc;
	}
	doc = yyjson_mut_doc_new(NULL);
	array = doc != NULL ? yyjson_mut_arr(doc) : NULL;
	if (doc == NULL || array == NULL) {
		yyjson_mut_doc_free(doc);
		free(path);
		tau_err_set(err, TAU_ERR_NOMEM, "session", "out of memory building messages");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, array);
	for (i = 0; i < depth; i++) {
		if (session->entries[path[i]].type != NULL &&
			strcmp(session->entries[path[i]].type, "compaction") == 0) {
			latest_compaction = i;
		}
	}
	if (latest_compaction != SIZE_MAX) {
		const char *first_kept =
			session->entries[path[latest_compaction]].first_kept_entry_id;

		start = latest_compaction + 1;
		if (first_kept != NULL) {
			for (i = 0; i < latest_compaction; i++) {
				const char *id = session->entries[path[i]].id;

				if (id != NULL && strcmp(id, first_kept) == 0) {
					start = i;
					break;
				}
			}
		}
		rc = append_compaction_summary_json(doc, array,
											&session->entries[path[latest_compaction]], err);
		if (rc != TAU_OK) {
			yyjson_mut_doc_free(doc);
			free(path);
			return rc;
		}
	}
	for (i = start; i < depth; i++) {
		const session_entry *entry = &session->entries[path[i]];

		if (latest_compaction != SIZE_MAX && i == latest_compaction) {
			continue;
		}
		if (entry->type == NULL) {
			continue;
		}
		if (strcmp(entry->type, "message") == 0) {
			rc = append_raw_message(doc, array, entry->json, err);
		} else if (strcmp(entry->type, "custom_message") == 0) {
			rc = append_custom_message_json(doc, array, entry, err);
		} else if (strcmp(entry->type, "branch_summary") == 0 &&
				   branch_summary_has_text(entry)) {
			rc = append_branch_summary_json(doc, array, entry, err);
		} else {
			continue;
		}
		if (rc != TAU_OK) {
			yyjson_mut_doc_free(doc);
			free(path);
			return rc;
		}
	}
	json = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &json_len);
	yyjson_mut_doc_free(doc);
	free(path);
	if (json == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "session", "failed to serialize messages");
		return TAU_ERR_JSON;
	}
	rc = tau_str_set(out, json, json_len, err);
	free(json);
	return rc;
}

int tau_session_active_message_count(const tau_session *session, size_t *out, tau_err *err) {
	size_t *path = NULL;
	size_t depth = 0;
	size_t latest_compaction = SIZE_MAX;
	size_t start = 0;
	size_t count = 0;
	size_t i;
	int rc;

	if (session == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null session or output");
		return TAU_ERR_INVALID;
	}
	*out = 0;
	rc = collect_branch_indices(session, NULL, &path, &depth, err);
	if (rc != TAU_OK) {
		return rc;
	}
	for (i = 0; i < depth; i++) {
		if (session->entries[path[i]].type != NULL &&
			strcmp(session->entries[path[i]].type, "compaction") == 0) {
			latest_compaction = i;
		}
	}
	if (latest_compaction != SIZE_MAX) {
		const char *first_kept =
			session->entries[path[latest_compaction]].first_kept_entry_id;

		count = 1;
		start = latest_compaction + 1;
		if (first_kept != NULL) {
			for (i = 0; i < latest_compaction; i++) {
				const char *id = session->entries[path[i]].id;

				if (id != NULL && strcmp(id, first_kept) == 0) {
					start = i;
					break;
				}
			}
		}
	}
	for (i = start; i < depth; i++) {
		const session_entry *entry = &session->entries[path[i]];

		if (latest_compaction != SIZE_MAX && i == latest_compaction) {
			continue;
		}
		if (entry->type == NULL) {
			continue;
		}
		if (strcmp(entry->type, "message") == 0 ||
			strcmp(entry->type, "custom_message") == 0 ||
			(strcmp(entry->type, "branch_summary") == 0 &&
			 branch_summary_has_text(entry))) {
			count++;
		}
	}
	free(path);
	*out = count;
	return TAU_OK;
}

int tau_session_entry_at(const tau_session *session, size_t index,
						 tau_session_entry_view *out) {
	if (session == NULL || out == NULL || index >= session->len) {
		return TAU_ERR_INVALID;
	}
	memset(out, 0, sizeof(*out));
	out->type = session->entries[index].type;
	out->id = session->entries[index].id;
	out->parent_id = session->entries[index].parent_id;
	out->timestamp = session->entries[index].timestamp;
	out->message = session->entries[index].has_message ? &session->entries[index].message : NULL;
	if (out->message != NULL) {
		out->usage = &out->message->usage;
	} else if (session->entries[index].has_usage) {
		out->usage = &session->entries[index].usage;
	}
	out->summary = session->entries[index].summary;
	out->first_kept_entry_id = session->entries[index].first_kept_entry_id;
	out->tokens_before = session->entries[index].tokens_before;
	out->timestamp_ms = session->entries[index].timestamp_ms;
	out->branch_from_id = session->entries[index].branch_from_id;
	out->custom_type = session->entries[index].custom_type;
	out->custom_content_json = session->entries[index].custom_content_json;
	out->custom_display = session->entries[index].custom_display;
	out->details_json = session->entries[index].details_json;
	out->has_bash_execution = session->entries[index].has_bash_execution;
	out->bash_command = session->entries[index].bash_command;
	out->bash_output = session->entries[index].bash_output;
	out->bash_exit_code = session->entries[index].bash_exit_code;
	out->bash_has_exit_code = session->entries[index].bash_has_exit_code;
	out->bash_cancelled = session->entries[index].bash_cancelled;
	out->bash_truncated = session->entries[index].bash_truncated;
	out->bash_full_output_path = session->entries[index].bash_full_output_path;
	out->bash_timestamp_ms = session->entries[index].bash_timestamp;
	out->bash_exclude_from_context = session->entries[index].bash_exclude_from_context;
	return TAU_OK;
}

int tau_session_entry_json(const tau_session *session, size_t index, tau_str *out,
						   tau_err *err) {
	if (session == NULL || out == NULL || index >= session->len ||
		session->entries[index].json == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "invalid entry index");
		return TAU_ERR_INVALID;
	}
	return tau_str_set(out, session->entries[index].json,
					   strlen(session->entries[index].json), err);
}

int tau_session_branch(tau_session *session, const char *entry_id, tau_err *err) {
	size_t i;

	if (session == NULL || entry_id == NULL || entry_id[0] == '\0') {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null session or entry id");
		return TAU_ERR_INVALID;
	}
	for (i = 0; i < session->len; i++) {
		if (strcmp(session->entries[i].id, entry_id) == 0) {
			return set_string(&session->leaf_id, entry_id, err);
		}
	}
	tau_err_set(err, TAU_ERR_INVALID, "session", "entry %s not found", entry_id);
	return TAU_ERR_INVALID;
}

void tau_session_reset_leaf(tau_session *session) {
	if (session == NULL) {
		return;
	}
	free(session->leaf_id);
	session->leaf_id = NULL;
}

static int refresh_name_from_entries(tau_session *session, tau_err *err) {
	const char *latest = NULL;
	size_t i;

	for (i = 0; i < session->len; i++) {
		if (strcmp(session->entries[i].type, "session_info") == 0) {
			latest = session->entries[i].name;
		}
	}
	return set_string(&session->name, latest, err);
}

int tau_session_fork(const tau_session *source, const char *cwd, const char *path,
					 tau_session **out, tau_err *err) {
	tau_session *forked = NULL;
	size_t i;
	int rc;

	if (source == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null source or output");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	rc = tau_session_new(cwd, path, &forked, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (source->path != NULL) {
		rc = set_string(&forked->parent_session, source->path, err);
		if (rc != TAU_OK) {
			goto fail;
		}
	}
	rc = ensure_capacity(forked, source->len, err);
	if (rc != TAU_OK) {
		goto fail;
	}
	for (i = 0; i < source->len; i++) {
		session_entry copy;

		rc = entry_copy(&copy, &source->entries[i], err);
		if (rc != TAU_OK) {
			goto fail;
		}
		forked->entries[forked->len++] = copy;
	}
	if (source->leaf_id != NULL) {
		rc = set_string(&forked->leaf_id, source->leaf_id, err);
		if (rc != TAU_OK) {
			goto fail;
		}
	}
	rc = refresh_name_from_entries(forked, err);
	if (rc == TAU_OK) {
		rc = persist_all(forked, true, err);
	}
	if (rc != TAU_OK) {
		goto fail;
	}
	*out = forked;
	return TAU_OK;

fail:
	tau_session_free(forked);
	return rc;
}

int tau_session_create_branched(const tau_session *source, const char *leaf_id,
								 const char *cwd, const char *path,
								 tau_session **out, tau_err *err) {
	tau_session *clone = NULL;
	size_t *indices = NULL;
	size_t count = 0;
	size_t i;
	const char *use_cwd;
	int rc;

	if (source == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null source or output");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	rc = collect_branch_indices(source, leaf_id, &indices, &count, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (count == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "session has no branch");
		rc = TAU_ERR_INVALID;
		goto done;
	}
	use_cwd = cwd != NULL ? cwd : source->cwd;
	rc = tau_session_new(use_cwd, path, &clone, err);
	if (rc != TAU_OK) {
		goto done;
	}
	if (source->path != NULL) {
		rc = set_string(&clone->parent_session, source->path, err);
		if (rc != TAU_OK) {
			goto done;
		}
	}
	rc = ensure_capacity(clone, count, err);
	if (rc != TAU_OK) {
		goto done;
	}
	for (i = 0; i < count; i++) {
		session_entry copy;

		rc = entry_copy(&copy, &source->entries[indices[i]], err);
		if (rc != TAU_OK) {
			goto done;
		}
		clone->entries[clone->len++] = copy;
	}
	rc = set_string(&clone->leaf_id, clone->entries[clone->len - 1].id, err);
	if (rc == TAU_OK) {
		rc = refresh_name_from_entries(clone, err);
	}
	if (rc == TAU_OK) {
		rc = persist_all(clone, true, err);
	}
	if (rc != TAU_OK) {
		goto done;
	}
	*out = clone;
	clone = NULL;

done:
	free(indices);
	tau_session_free(clone);
	return rc;
}

int tau_session_append_message(tau_session *session, const tau_ai_message *message,
							   char **out_id, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *message_value;
	char *id = NULL;
	char *timestamp = NULL;
	int rc;

	if (session == NULL || message == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null session or message");
		return TAU_ERR_INVALID;
	}
	if (out_id != NULL) {
		*out_id = NULL;
	}
	rc = build_entry(session, "message", &doc, &root, &id, &timestamp, err);
	if (rc != TAU_OK) {
		return rc;
	}
	rc = message_to_json_value(doc, message, &message_value, err);
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "message", message_value, err);
	}
	if (rc == TAU_OK) {
		rc = add_entry(session, "message", doc, root, id, timestamp, message, out_id, err);
	}
	yyjson_mut_doc_free(doc);
	free(id);
	free(timestamp);
	return rc;
}

int tau_session_append_bash_execution(tau_session *session, const tau_bash_execution *bash,
									  char **out_id, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *message;
	char *id = NULL;
	char *timestamp = NULL;
	char *command_copy = NULL;
	char *output_copy = NULL;
	char *full_path_copy = NULL;
	const char *command;
	const char *output;
	int64_t timestamp_ms;
	int rc;

	if (session == NULL || bash == NULL || bash->command == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "invalid bash execution entry");
		return TAU_ERR_INVALID;
	}
	if (out_id != NULL) {
		*out_id = NULL;
	}
	command = bash->command;
	output = bash->output != NULL ? bash->output : "";
	timestamp_ms = bash->timestamp_ms != 0 ? bash->timestamp_ms : (int64_t)tau_wall_ms();
	command_copy = dup_cstr(command, err);
	output_copy = dup_cstr(output, err);
	full_path_copy = dup_cstr(bash->full_output_path, err);
	if (command_copy == NULL || output_copy == NULL ||
		(bash->full_output_path != NULL && full_path_copy == NULL)) {
		free(command_copy);
		free(output_copy);
		free(full_path_copy);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	rc = build_entry(session, "message", &doc, &root, &id, &timestamp, err);
	if (rc != TAU_OK) {
		free(command_copy);
		free(output_copy);
		free(full_path_copy);
		return rc;
	}
	message = yyjson_mut_obj(doc);
	if (message == NULL) {
		rc = TAU_ERR_NOMEM;
		tau_err_set(err, rc, "session", "out of memory building bash execution");
	} else {
		rc = add_str(doc, message, "role", "bashExecution", err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, message, "command", command, err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, message, "output", output, err);
	}
	if (rc == TAU_OK && bash->has_exit_code) {
		rc = add_int(doc, message, "exitCode", bash->exit_code, err);
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, message, "cancelled", bash->cancelled, err);
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, message, "truncated", bash->truncated, err);
	}
	if (rc == TAU_OK && bash->full_output_path != NULL) {
		rc = add_str(doc, message, "fullOutputPath", bash->full_output_path, err);
	}
	if (rc == TAU_OK) {
		rc = add_int(doc, message, "timestamp", timestamp_ms, err);
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, message, "excludeFromContext", bash->exclude_from_context, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "message", message, err);
	}
	if (rc == TAU_OK) {
		rc = add_entry(session, "message", doc, root, id, timestamp, NULL, out_id, err);
	}
	if (rc == TAU_OK && session->len != 0 && id != NULL &&
		session->entries[session->len - 1].id != NULL &&
		strcmp(session->entries[session->len - 1].id, id) == 0) {
		session_entry *entry = &session->entries[session->len - 1];

		entry->has_bash_execution = true;
		entry->bash_command = command_copy;
		entry->bash_output = output_copy;
		entry->bash_output_len = strlen(output);
		entry->bash_full_output_path = full_path_copy;
		entry->bash_exit_code = bash->exit_code;
		entry->bash_has_exit_code = bash->has_exit_code;
		entry->bash_cancelled = bash->cancelled;
		entry->bash_truncated = bash->truncated;
		entry->bash_exclude_from_context = bash->exclude_from_context;
		entry->bash_timestamp = timestamp_ms;
		command_copy = NULL;
		output_copy = NULL;
		full_path_copy = NULL;
		if (!session->flushed) {
			rc = persist_all(session, true, err);
		}
	}
	yyjson_mut_doc_free(doc);
	free(id);
	free(timestamp);
	free(command_copy);
	free(output_copy);
	free(full_path_copy);
	return rc;
}

int tau_session_append_compaction(tau_session *session, const char *summary,
								  const char *first_kept_entry_id, uint64_t tokens_before,
								  const tau_ai_usage *usage, char **out_id, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *usage_value = NULL;
	char *id = NULL;
	char *timestamp = NULL;
	char *summary_copy = NULL;
	char *kept_copy = NULL;
	int64_t tokens = tokens_before > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)tokens_before;
	int rc;

	if (session == NULL || summary == NULL || first_kept_entry_id == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "invalid compaction entry");
		return TAU_ERR_INVALID;
	}
	if (out_id != NULL) {
		*out_id = NULL;
	}
	summary_copy = dup_cstr(summary, err);
	kept_copy = dup_cstr(first_kept_entry_id, err);
	if (summary_copy == NULL || kept_copy == NULL) {
		free(summary_copy);
		free(kept_copy);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	rc = build_entry(session, "compaction", &doc, &root, &id, &timestamp, err);
	if (rc != TAU_OK) {
		free(summary_copy);
		free(kept_copy);
		return rc;
	}
	rc = add_str(doc, root, "summary", summary, err);
	if (rc == TAU_OK) {
		rc = add_str(doc, root, "firstKeptEntryId", first_kept_entry_id, err);
	}
	if (rc == TAU_OK) {
		rc = add_int(doc, root, "tokensBefore", tokens, err);
	}
	if (rc == TAU_OK && usage != NULL) {
		rc = usage_to_json(doc, usage, &usage_value, err);
		if (rc == TAU_OK) {
			rc = add_val(doc, root, "usage", usage_value, err);
		}
	}
	if (rc == TAU_OK) {
		rc = add_entry(session, "compaction", doc, root, id, timestamp, NULL, out_id, err);
	}
	if (session->len != 0 && id != NULL && session->entries[session->len - 1].id != NULL &&
		strcmp(session->entries[session->len - 1].id, id) == 0) {
		session->entries[session->len - 1].summary = summary_copy;
		session->entries[session->len - 1].first_kept_entry_id = kept_copy;
		session->entries[session->len - 1].tokens_before = tokens_before;
		if (usage != NULL) {
			session->entries[session->len - 1].usage = *usage;
			session->entries[session->len - 1].has_usage = true;
		}
		summary_copy = NULL;
		kept_copy = NULL;
	}
	yyjson_mut_doc_free(doc);
	free(summary_copy);
	free(kept_copy);
	free(id);
	free(timestamp);
	return rc;
}

int tau_session_append_model_change(tau_session *session, const char *provider,
									const char *model_id, char **out_id, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	char *id = NULL;
	char *timestamp = NULL;
	int rc;

	if (session == NULL || provider == NULL || model_id == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "invalid model change");
		return TAU_ERR_INVALID;
	}
	if (out_id != NULL) {
		*out_id = NULL;
	}
	rc = build_entry(session, "model_change", &doc, &root, &id, &timestamp, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (add_str(doc, root, "provider", provider, err) != TAU_OK ||
		add_str(doc, root, "modelId", model_id, err) != TAU_OK) {
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
	} else {
		rc = add_entry(session, "model_change", doc, root, id, timestamp, NULL, out_id, err);
	}
	yyjson_mut_doc_free(doc);
	free(id);
	free(timestamp);
	return rc;
}

int tau_session_append_thinking_level_change(tau_session *session, const char *level,
											 char **out_id, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	char *id = NULL;
	char *timestamp = NULL;
	int rc;

	if (session == NULL || level == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "invalid thinking level change");
		return TAU_ERR_INVALID;
	}
	if (out_id != NULL) {
		*out_id = NULL;
	}
	rc = build_entry(session, "thinking_level_change", &doc, &root, &id, &timestamp, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (add_str(doc, root, "thinkingLevel", level, err) != TAU_OK) {
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
	} else {
		rc = add_entry(session, "thinking_level_change", doc, root, id, timestamp, NULL, out_id,
					   err);
	}
	yyjson_mut_doc_free(doc);
	free(id);
	free(timestamp);
	return rc;
}

int tau_session_append_session_info(tau_session *session, const char *name, char **out_id,
									   tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	char *id = NULL;
	char *timestamp = NULL;
	char *clean = NULL;
	tau_err name_err;
	int rc;

	if (session == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "invalid session info");
		return TAU_ERR_INVALID;
	}
	if (out_id != NULL) {
		*out_id = NULL;
	}
	tau_err_clear(&name_err);
	clean = sanitize_session_name(name, &name_err);
	if (name != NULL && clean == NULL && name_err.code != TAU_OK) {
		if (err != NULL) {
			*err = name_err;
		}
		return name_err.code;
	}
	rc = build_entry(session, "session_info", &doc, &root, &id, &timestamp, err);
	if (rc != TAU_OK) {
		free(clean);
		return rc;
	}
	if (add_str(doc, root, "name", clean != NULL ? clean : "", err) != TAU_OK) {
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
	} else {
		rc = add_entry(session, "session_info", doc, root, id, timestamp, NULL, out_id, err);
	}
	if (rc == TAU_OK && session->len != 0 && id != NULL &&
		session->entries[session->len - 1].id != NULL &&
		strcmp(session->entries[session->len - 1].id, id) == 0) {
		session->entries[session->len - 1].name = clean;
		clean = NULL;
		rc = set_string(&session->name, session->entries[session->len - 1].name, err);
	}
	yyjson_mut_doc_free(doc);
	free(clean);
	free(id);
	free(timestamp);
	return rc;
}

int tau_session_set_parent_session(tau_session *session, const char *parent, tau_err *err) {
	if (session == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null session");
		return TAU_ERR_INVALID;
	}
	if (session->flushed) {
		tau_err_set(err, TAU_ERR_STATE, "session",
					"cannot change parentSession after the session was written");
		return TAU_ERR_STATE;
	}
	return set_string(&session->parent_session, parent, err);
}

int tau_session_append_usage(tau_session *session, const char *kind, const char *provider,
							 const char *model, const tau_ai_usage *usage, const char *note,
							 char **out_id, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *usage_value;
	char *id = NULL;
	char *timestamp = NULL;
	int rc;

	if (session == NULL || kind == NULL || provider == NULL || model == NULL || usage == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "invalid usage entry");
		return TAU_ERR_INVALID;
	}
	if (out_id != NULL) {
		*out_id = NULL;
	}
	rc = build_entry(session, "usage", &doc, &root, &id, &timestamp, err);
	if (rc != TAU_OK) {
		return rc;
	}
	rc = usage_to_json(doc, usage, &usage_value, err);
	if (rc == TAU_OK) {
		rc = add_str(doc, root, "kind", kind, err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, root, "provider", provider, err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, root, "model", model, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "usage", usage_value, err);
	}
	if (rc == TAU_OK && note != NULL) {
		rc = add_str(doc, root, "note", note, err);
	}
	if (rc == TAU_OK) {
		rc = add_entry(session, "usage", doc, root, id, timestamp, NULL, out_id, err);
	}
	if (session->len != 0 && id != NULL && session->entries[session->len - 1].id != NULL &&
		strcmp(session->entries[session->len - 1].id, id) == 0) {
		session->entries[session->len - 1].usage = *usage;
		session->entries[session->len - 1].has_usage = true;
	}
	yyjson_mut_doc_free(doc);
	free(id);
	free(timestamp);
	return rc;
}

int tau_session_write(tau_session *session, tau_err *err) {
	if (session == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null session");
		return TAU_ERR_INVALID;
	}
	return persist_all(session, false, err);
}

int tau_session_flush(tau_session *session, tau_err *err) {
	if (session == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "session", "null session");
		return TAU_ERR_INVALID;
	}
	if (session->path == NULL || session->flushed) {
		return TAU_OK;
	}
	return persist_all(session, true, err);
}
