#include "cli/rpc.h"

#include "agent/agent.h"
#include "coding/bash_exec.h"
#include "coding/compaction.h"
#include "coding/events.h"
#include "coding/export_html.h"
#include "coding/image.h"
#include "coding/usage.h"
#include "core/base64.h"
#include "core/buf.h"
#include "core/json.h"
#include "core/str.h"
#include "core/uuid.h"
#include "core/vec.h"
#include "ext/extension.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "platform/signal.h"
#include "platform/stdout_writer.h"
#include "platform/thread.h"
#include "platform/time.h"
#include "tau/extension.h"

#include "yyjson.h"

#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

/*
 * JSONL input queue shared by the stdin reader thread and the main thread.
 * Only this queue is touched by both threads; the agent, session and stdout
 * remain owned by the main thread.
 */
typedef struct {
	tau_mutex *mutex;
	tau_cond *cond;
	tau_vec lines; /* char * */
	tau_thread *thread;
	bool eof;
	bool stopped;
	bool has_error;
	bool bash_abort;
	tau_err error;
} rpc_input;

typedef struct rpc_event_output rpc_event_output;

typedef struct {
	tau_rpc_runtime *runtime;
	tau_agent_queue_mode steering_mode;
	tau_agent_queue_mode follow_up_mode;
	bool auto_retry;
	/* True while a prompt is running on the main thread. */
	bool streaming;
	/* User messages queued by steer/follow_up while the RPC loop is idle or
	 * while a prompt is running. Each entry owns its content, including any
	 * attached images. */
	tau_vec steering;
	tau_vec follow_up;
	/* Commands received during a prompt that must run after it settles. */
	tau_vec deferred; /* char * */
	rpc_input *input;
	tau_stdout_writer *writer;
	/* Set while a prompt owns an agent; UI callbacks use these to dispatch
	 * control commands while they wait for a response. */
	tau_agent *ui_agent;
	rpc_event_output *ui_out;
	/* Set by an abort control while a command owns a UI request and no agent
	 * exists to abort. */
	bool ui_cancel;
} rpc_state;

/*
 * Async-signal-safe shutdown flag. It is set by rpc_signal_handler() and
 * polled by tau_rpc_loop().
 */
static volatile sig_atomic_t rpc_stop_signal = 0;

/*
 * Active RPC state for the queued stdout writer. The pointer is set and
 * cleared by tau_rpc_loop() on the main thread; no other thread reads it.
 */
static rpc_state *rpc_active_state = NULL;

static void rpc_signal_handler(int signo) {
	rpc_stop_signal = signo;
}

static void rpc_input_set_error(rpc_input *input, const tau_err *err) {
	tau_err copy;

	tau_err_clear(&copy);
	if (err != NULL && err->code != TAU_OK) {
		copy = *err;
	} else {
		tau_err_set(&copy, TAU_ERR_IO, "rpc", "failed to read stdin");
	}
	tau_mutex_lock(input->mutex);
	if (!input->has_error) {
		input->error = copy;
		input->has_error = true;
	}
	input->eof = true;
	tau_cond_signal(input->cond);
	tau_mutex_unlock(input->mutex);
}

static void rpc_writer_failed(void *ctx) {
	tau_err err;

	tau_err_set(&err, TAU_ERR_IO, "rpc", "failed to write stdout");
	rpc_input_set_error((rpc_input *)ctx, &err);
}

static int rpc_input_push(rpc_input *input, char *line, tau_err *err) {
	char **slot;
	int rc = TAU_OK;

	tau_mutex_lock(input->mutex);
	if (input->stopped) {
		tau_mutex_unlock(input->mutex);
		free(line);
		return TAU_OK;
	}
	slot = (char **)tau_vec_push(&input->lines, err);
	if (slot == NULL) {
		rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		if (!input->has_error) {
			input->error = *err;
			input->has_error = true;
		}
		free(line);
	} else {
		*slot = line;
		tau_cond_signal(input->cond);
	}
	tau_mutex_unlock(input->mutex);
	return rc;
}

static char *rpc_input_pop(rpc_input *input, bool *eof, tau_err *err) {
	char *line = NULL;

	tau_err_clear(err);
	if (eof != NULL) {
		*eof = false;
	}
	tau_mutex_lock(input->mutex);
	for (;;) {
		char **items;

		if (input->lines.len != 0) {
			items = (char **)input->lines.data;
			line = items[0];
			input->lines.len--;
			if (input->lines.len != 0) {
				memmove(&items[0], &items[1], input->lines.len * sizeof(*items));
			}
			items[input->lines.len] = NULL;
			break;
		}
		if (input->eof || input->stopped) {
			if (eof != NULL) {
				*eof = input->eof;
			}
			if (input->has_error) {
				*err = input->error;
			}
			break;
		}
		if (tau_cond_wait(input->cond, input->mutex, err) != TAU_OK) {
			break;
		}
	}
	tau_mutex_unlock(input->mutex);
	return line;
}

static char *rpc_input_pop_timeout(rpc_input *input, uint32_t timeout_ms, bool *eof,
								   bool *timed_out, tau_err *err) {
	char *line = NULL;

	tau_err_clear(err);
	if (eof != NULL) {
		*eof = false;
	}
	if (timed_out != NULL) {
		*timed_out = false;
	}
	if (input == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "rpc", "null input queue");
		return NULL;
	}
	if (timeout_ms == 0) {
		return rpc_input_pop(input, eof, err);
	}
	tau_mutex_lock(input->mutex);
	for (;;) {
		char **items;

		if (input->lines.len != 0) {
			items = (char **)input->lines.data;
			line = items[0];
			input->lines.len--;
			if (input->lines.len != 0) {
				memmove(&items[0], &items[1], input->lines.len * sizeof(*items));
			}
			items[input->lines.len] = NULL;
			break;
		}
		if (input->eof || input->stopped) {
			if (eof != NULL) {
				*eof = input->eof;
			}
			if (input->has_error) {
				*err = input->error;
			}
			break;
		}
		{
			int rc = tau_cond_timedwait(input->cond, input->mutex, timeout_ms, err);

			if (rc == TAU_ERR_TIMEOUT) {
				if (input->lines.len != 0) {
					continue;
				}
				if (timed_out != NULL) {
					*timed_out = true;
				}
				break;
			}
			if (rc != TAU_OK) {
				break;
			}
		}
	}
	tau_mutex_unlock(input->mutex);
	return line;
}

static char *rpc_input_try_pop(rpc_input *input) {
	char *line = NULL;

	if (input == NULL) {
		return NULL;
	}
	tau_mutex_lock(input->mutex);
	if (input->lines.len != 0) {
		char **items = (char **)input->lines.data;

		line = items[0];
		input->lines.len--;
		if (input->lines.len != 0) {
			memmove(&items[0], &items[1], input->lines.len * sizeof(*items));
		}
		items[input->lines.len] = NULL;
	}
	tau_mutex_unlock(input->mutex);
	return line;
}

static void rpc_input_stop(rpc_input *input) {
	if (input == NULL || input->mutex == NULL) {
		return;
	}
	tau_mutex_lock(input->mutex);
	input->stopped = true;
	tau_cond_signal(input->cond);
	tau_mutex_unlock(input->mutex);
}

static bool rpc_input_should_stop(rpc_input *input) {
	bool stopped;

	if (input == NULL || input->mutex == NULL) {
		return true;
	}
	tau_mutex_lock(input->mutex);
	stopped = input->stopped;
	tau_mutex_unlock(input->mutex);
	return stopped;
}

static void rpc_input_set_bash_abort(rpc_input *input) {
	if (input == NULL || input->mutex == NULL) {
		return;
	}
	tau_mutex_lock(input->mutex);
	input->bash_abort = true;
	tau_mutex_unlock(input->mutex);
}

static bool rpc_input_bash_abort_requested(rpc_input *input) {
	bool requested;

	if (input == NULL || input->mutex == NULL) {
		return false;
	}
	tau_mutex_lock(input->mutex);
	requested = input->bash_abort;
	tau_mutex_unlock(input->mutex);
	return requested;
}

static void rpc_input_clear_bash_abort(rpc_input *input) {
	if (input == NULL || input->mutex == NULL) {
		return;
	}
	tau_mutex_lock(input->mutex);
	input->bash_abort = false;
	tau_mutex_unlock(input->mutex);
}

static int rpc_reader_append(char **buf, size_t *len, size_t *cap, const char *data, size_t n,
							 tau_err *err) {
	size_t need;
	size_t next_cap;
	char *next;

	if (n > SIZE_MAX - *len - 1) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "input line is too large");
		return TAU_ERR_NOMEM;
	}
	need = *len + n + 1;
	if (need > *cap) {
		next_cap = *cap != 0 ? *cap : 4096;
		while (next_cap < need) {
			if (next_cap > SIZE_MAX / 2) {
				next_cap = need;
				break;
			}
			next_cap *= 2;
		}
		next = (char *)realloc(*buf, next_cap);
		if (next == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory reading stdin");
			return TAU_ERR_NOMEM;
		}
		*buf = next;
		*cap = next_cap;
	}
	memcpy(*buf + *len, data, n);
	*len += n;
	(*buf)[*len] = '\0';
	return TAU_OK;
}

static bool rpc_line_is_abort_bash(const char *line) {
	tau_json json;
	tau_err parse_err;
	const char *type;
	bool match = false;

	if (line == NULL || strstr(line, "abort_bash") == NULL) {
		return false;
	}
	tau_json_init(&json);
	tau_err_clear(&parse_err);
	if (tau_json_parse(&json, line, strlen(line), &parse_err) == TAU_OK &&
		tau_json_is_object(&json)) {
		type = tau_json_get_str(&json, "type");
		match = type != NULL && strcmp(type, "abort_bash") == 0;
	}
	tau_json_free(&json);
	return match;
}

static int rpc_reader_process_lines(rpc_input *input, char *buf, size_t *len, tau_err *err) {
	size_t start = 0;

	for (;;) {
		char *newline = (char *)memchr(buf + start, '\n', *len - start);
		size_t line_len;
		char *line;

		if (newline == NULL) {
			break;
		}
		line_len = (size_t)(newline - (buf + start));
		if (line_len != 0 && buf[start + line_len - 1] == '\r') {
			line_len--;
		}
		if (line_len != 0) {
			line = (char *)malloc(line_len + 1);
			if (line == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory reading stdin");
				return TAU_ERR_NOMEM;
			}
			memcpy(line, buf + start, line_len);
			line[line_len] = '\0';
			if (rpc_line_is_abort_bash(line)) {
				rpc_input_set_bash_abort(input);
			}
			if (rpc_input_push(input, line, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		}
		start = (size_t)(newline - buf) + 1;
	}
	if (start != 0) {
		memmove(buf, buf + start, *len - start);
		*len -= start;
	}
	return TAU_OK;
}

static void *rpc_reader_main(void *arg) {
	rpc_input *input = (rpc_input *)arg;
	char chunk[4096];
	char *buf = NULL;
	size_t len = 0;
	size_t cap = 0;
	struct pollfd pfd;
	tau_err err;

	tau_err_clear(&err);
	pfd.fd = STDIN_FILENO;
	pfd.events = POLLIN;
	pfd.revents = 0;
	for (;;) {
		int poll_rc;
		ssize_t n;

		if (rpc_stop_signal != 0 || rpc_input_should_stop(input)) {
			break;
		}
		poll_rc = poll(&pfd, 1, 200);
		if (poll_rc < 0) {
			if (errno == EINTR) {
				continue;
			}
			tau_err_set(&err, TAU_ERR_IO, "rpc", "failed to poll stdin: %s", strerror(errno));
			rpc_input_set_error(input, &err);
			break;
		}
		if (poll_rc == 0) {
			continue;
		}
		n = read(STDIN_FILENO, chunk, sizeof(chunk));
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			tau_err_set(&err, TAU_ERR_IO, "rpc", "failed to read stdin: %s", strerror(errno));
			rpc_input_set_error(input, &err);
			break;
		}
		if (n == 0) {
			break;
		}
		if (rpc_reader_append(&buf, &len, &cap, chunk, (size_t)n, &err) != TAU_OK ||
			rpc_reader_process_lines(input, buf, &len, &err) != TAU_OK) {
			rpc_input_set_error(input, &err);
			break;
		}
	}
	if (rpc_stop_signal == 0 && len != 0) {
		if (buf[len - 1] == '\r') {
			len--;
		}
		if (len != 0) {
			char *line = (char *)malloc(len + 1);

			if (line == NULL) {
				tau_err_set(&err, TAU_ERR_NOMEM, "rpc", "out of memory reading stdin");
				rpc_input_set_error(input, &err);
			} else {
				memcpy(line, buf, len);
				line[len] = '\0';
				if (rpc_line_is_abort_bash(line)) {
					rpc_input_set_bash_abort(input);
				}
				if (rpc_input_push(input, line, &err) != TAU_OK) {
					rpc_input_set_error(input, &err);
				}
			}
		}
	}
	free(buf);
	tau_mutex_lock(input->mutex);
	input->eof = true;
	tau_cond_signal(input->cond);
	tau_mutex_unlock(input->mutex);
	return NULL;
}

static int rpc_input_init(rpc_input *input, tau_err *err) {
	int rc;

	memset(input, 0, sizeof(*input));
	rc = tau_vec_init(&input->lines, sizeof(char *), err);
	if (rc == TAU_OK) {
		rc = tau_mutex_init(&input->mutex, err);
	}
	if (rc == TAU_OK) {
		rc = tau_cond_init(&input->cond, err);
	}
	if (rc == TAU_OK) {
		rc = tau_thread_start(&input->thread, rpc_reader_main, input, err);
	}
	if (rc != TAU_OK) {
		rpc_input_stop(input);
		if (input->thread != NULL) {
			tau_err join_err;

			tau_err_clear(&join_err);
			(void)tau_thread_join(input->thread, &join_err);
			input->thread = NULL;
		}
		tau_vec_free(&input->lines);
		tau_cond_free(input->cond);
		tau_mutex_free(input->mutex);
		input->cond = NULL;
		input->mutex = NULL;
	}
	return rc;
}

static void rpc_input_free(rpc_input *input) {
	size_t i;

	if (input == NULL) {
		return;
	}
	rpc_input_stop(input);
	if (input->thread != NULL) {
		tau_err err;

		tau_err_clear(&err);
		(void)tau_thread_join(input->thread, &err);
		input->thread = NULL;
	}
	for (i = 0; i < input->lines.len; i++) {
		free(*(char **)tau_vec_at(&input->lines, i));
	}
	tau_vec_free(&input->lines);
	tau_cond_free(input->cond);
	tau_mutex_free(input->mutex);
	memset(input, 0, sizeof(*input));
}

struct rpc_event_output {
	rpc_state *state;
	rpc_input *input;
	tau_agent *agent;
	tau_session *session;
	bool failed;
	tau_err error;
};

static void rpc_drain_controls(rpc_event_output *out);
static int rpc_handle_control_line(rpc_event_output *out, char *line, tau_err *err);

static int add_str(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key,
				   const char *value, tau_err *err) {
	if (!yyjson_mut_obj_add_strcpy(doc, obj, key, value != NULL ? value : "")) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_uint(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, uint64_t value,
					tau_err *err) {
	if (!yyjson_mut_obj_add_uint(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_int(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, int value,
				   tau_err *err) {
	if (!yyjson_mut_obj_add_int(doc, obj, key, (int64_t)value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_real(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, double value,
					tau_err *err) {
	if (!yyjson_mut_obj_add_real(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_bool(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, bool value,
					tau_err *err) {
	if (!yyjson_mut_obj_add_bool(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_null(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, tau_err *err) {
	if (!yyjson_mut_obj_add_null(doc, obj, key)) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static int add_val(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key,
				   yyjson_mut_val *value, tau_err *err) {
	if (!yyjson_mut_obj_add_val(doc, obj, key, value)) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building JSON");
		return TAU_ERR_NOMEM;
	}
	return TAU_OK;
}

static const char *error_text(const tau_err *err, const char *fallback) {
	if (err != NULL && err->code != TAU_OK && err->message[0] != '\0') {
		return err->message;
	}
	return fallback;
}

static int write_line(const char *data, size_t len, tau_err *err) {
	int rc;

	if (rpc_active_state == NULL || rpc_active_state->writer == NULL) {
		tau_err_set(err, TAU_ERR_STATE, "rpc", "stdout writer is not active");
		return TAU_ERR_STATE;
	}
	rc = tau_stdout_writer_write(rpc_active_state->writer, data, len, err);
	if (rc == TAU_OK) {
		rc = tau_stdout_writer_write(rpc_active_state->writer, "\n", 1, err);
	}
	return rc;
}

static int send_doc(yyjson_mut_doc *doc, tau_err *err) {
	char *text;
	size_t len = 0;
	int rc;

	text = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &len);
	if (text == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "rpc", "failed to serialize response");
		return TAU_ERR_JSON;
	}
	rc = write_line(text, len, err);
	free(text);
	return rc;
}

static void rpc_ui_set_public_error(tau_error *error, const tau_err *err) {
	if (error == NULL) {
		return;
	}
	error->code = (tau_status)(err != NULL ? err->code : TAU_ERR_STATE);
	if (err != NULL && err->message[0] != '\0') {
		(void)snprintf(error->message, sizeof(error->message), "%s", err->message);
	} else {
		error->message[0] = '\0';
	}
}

static char *rpc_dup_text(const char *text, tau_err *err) {
	size_t len;
	char *copy;

	if (text == NULL) {
		return NULL;
	}
	len = strlen(text);
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory copying UI response");
		return NULL;
	}
	memcpy(copy, text, len + 1);
	return copy;
}

static int add_str_array(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key,
						 const char *const *values, size_t count, tau_err *err) {
	yyjson_mut_val *array = yyjson_mut_arr(doc);
	size_t i;

	if (array == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building UI request");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < count; i++) {
		if (!yyjson_mut_arr_add_strcpy(doc, array, values[i] != NULL ? values[i] : "")) {
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building UI request");
			return TAU_ERR_NOMEM;
		}
	}
	return add_val(doc, obj, key, array, err);
}

static const char *rpc_ui_method_name(tau_extension_ui_method method) {
	switch (method) {
	case TAU_EXTENSION_UI_SELECT:
		return "select";
	case TAU_EXTENSION_UI_CONFIRM:
		return "confirm";
	case TAU_EXTENSION_UI_INPUT:
		return "input";
	case TAU_EXTENSION_UI_EDITOR:
		return "editor";
	case TAU_EXTENSION_UI_NOTIFY:
		return "notify";
	case TAU_EXTENSION_UI_SET_STATUS:
		return "setStatus";
	case TAU_EXTENSION_UI_SET_WIDGET:
		return "setWidget";
	case TAU_EXTENSION_UI_SET_TITLE:
		return "setTitle";
	case TAU_EXTENSION_UI_SET_EDITOR_TEXT:
		return "set_editor_text";
	default:
		return NULL;
	}
}

static bool rpc_ui_is_dialog(tau_extension_ui_method method) {
	return method == TAU_EXTENSION_UI_SELECT || method == TAU_EXTENSION_UI_CONFIRM ||
		   method == TAU_EXTENSION_UI_INPUT || method == TAU_EXTENSION_UI_EDITOR;
}

static void rpc_ui_mark_failure(rpc_state *state, const tau_err *err) {
	if (state != NULL && state->ui_out != NULL && !state->ui_out->failed) {
		state->ui_out->failed = true;
		if (err != NULL && err->code != TAU_OK) {
			state->ui_out->error = *err;
		}
	}
}

static int rpc_ui_wait(rpc_state *state, const char *id, uint32_t timeout_ms,
					   tau_extension_ui_response *response, tau_err *err) {
	uint64_t deadline = timeout_ms != 0 ? tau_now_ms() + (uint64_t)timeout_ms : 0;

	if (state->ui_cancel) {
		response->cancelled = true;
		return TAU_OK;
	}
	for (;;) {
		bool eof = false;
		bool timed_out = false;
		uint32_t wait_ms = 0;
		char *line;
		tau_json json;
		const char *type;
		int rc;

		if (deadline != 0) {
			uint64_t now = tau_now_ms();

			if (now >= deadline) {
				response->cancelled = true;
				return TAU_OK;
			}
			wait_ms = (uint32_t)(deadline - now);
			if (wait_ms == 0) {
				wait_ms = 1;
			}
		}
		line = rpc_input_pop_timeout(state->input, wait_ms, &eof, &timed_out, err);
		if (line == NULL) {
			if (timed_out || eof || err == NULL || err->code == TAU_OK) {
				response->cancelled = true;
			}
			if (eof && state->ui_agent != NULL) {
				tau_agent_abort(state->ui_agent);
			}
			return err != NULL && err->code != TAU_OK ? err->code : TAU_OK;
		}
		tau_json_init(&json);
		if (tau_json_parse(&json, line, strlen(line), err) != TAU_OK) {
			tau_json_free(&json);
			tau_err_clear(err);
			rc = rpc_handle_control_line(state->ui_out, line, err);
			if (rc != TAU_OK) {
				return rc;
			}
			if (state->ui_out->failed) {
				if (err != NULL && state->ui_out->error.code != TAU_OK) {
					*err = state->ui_out->error;
				}
				return TAU_ERR_IO;
			}
			continue;
		}
		type = tau_json_get_str(&json, "type");
		if (type != NULL && strcmp(type, "extension_ui_response") == 0) {
			const char *response_id = tau_json_get_str(&json, "id");

			if (response_id != NULL && strcmp(response_id, id) == 0) {
				bool cancelled = false;

				if (tau_json_get_bool(&json, "cancelled", &cancelled) && cancelled) {
					response->cancelled = true;
				} else {
					const char *value = tau_json_get_str(&json, "value");

					if (value != NULL) {
						response->value = rpc_dup_text(value, err);
						if (response->value == NULL) {
							tau_json_free(&json);
							free(line);
							return err != NULL ? err->code : TAU_ERR_NOMEM;
						}
					} else {
						bool confirmed = false;

						if (tau_json_get_bool(&json, "confirmed", &confirmed)) {
							response->confirmed = confirmed;
						} else {
							response->cancelled = true;
						}
					}
				}
				tau_json_free(&json);
				free(line);
				return TAU_OK;
			}
			tau_json_free(&json);
			free(line);
			continue;
		}
		tau_json_free(&json);
		rc = rpc_handle_control_line(state->ui_out, line, err);
		if (rc != TAU_OK) {
			return rc;
		}
		if (state->ui_out->failed) {
			if (err != NULL && state->ui_out->error.code != TAU_OK) {
				*err = state->ui_out->error;
			}
			return TAU_ERR_IO;
		}
		if (rpc_stop_signal != 0 || state->ui_cancel ||
			(state->ui_agent != NULL && tau_agent_aborted(state->ui_agent))) {
			if (state->ui_agent != NULL) {
				tau_agent_abort(state->ui_agent);
			}
			response->cancelled = true;
			return TAU_OK;
		}
	}
}

static tau_status rpc_ui_request(void *ctx, const tau_extension_ui_request *request,
								 tau_extension_ui_response *response, tau_error *error) {
	rpc_state *state = (rpc_state *)ctx;
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	char id[37];
	tau_err err;
	const char *method;
	bool dialog;
	int rc;

	if (response != NULL) {
		memset(response, 0, sizeof(*response));
	}
	if (state == NULL || request == NULL) {
		tau_err_set(&err, TAU_ERR_INVALID, "rpc", "invalid extension UI request");
		rpc_ui_set_public_error(error, &err);
		return TAU_STATUS_INVALID;
	}
	method = rpc_ui_method_name(request->method);
	if (method == NULL) {
		tau_err_set(&err, TAU_ERR_INVALID, "rpc", "unknown extension UI method");
		rpc_ui_set_public_error(error, &err);
		return TAU_STATUS_INVALID;
	}
	dialog = rpc_ui_is_dialog(request->method);
	if (state->ui_out == NULL || state->ui_out->failed || state->ui_cancel) {
		if (response != NULL && dialog) {
			response->cancelled = true;
		}
		return TAU_STATUS_OK;
	}
	tau_err_clear(&err);
	if (tau_uuid_v4_string(id, &err) != TAU_OK) {
		rpc_ui_set_public_error(error, &err);
		return (tau_status)err.code;
	}
	doc = yyjson_mut_doc_new(NULL);
	root = doc != NULL ? yyjson_mut_obj(doc) : NULL;
	if (doc == NULL || root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(&err, TAU_ERR_NOMEM, "rpc", "out of memory building UI request");
		rpc_ui_set_public_error(error, &err);
		return TAU_STATUS_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	rc = add_str(doc, root, "type", "extension_ui_request", &err);
	if (rc == TAU_OK) {
		rc = add_str(doc, root, "id", id, &err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, root, "method", method, &err);
	}
	switch (request->method) {
	case TAU_EXTENSION_UI_SELECT:
		if (rc == TAU_OK) {
			rc = add_str(doc, root, "title", request->title, &err);
		}
		if (rc == TAU_OK) {
			rc = add_str_array(doc, root, "options", request->options, request->option_count,
							   &err);
		}
		if (rc == TAU_OK && request->timeout_ms != 0) {
			rc = add_uint(doc, root, "timeout", request->timeout_ms, &err);
		}
		break;
	case TAU_EXTENSION_UI_CONFIRM:
		if (rc == TAU_OK) {
			rc = add_str(doc, root, "title", request->title, &err);
		}
		if (rc == TAU_OK) {
			rc = add_str(doc, root, "message", request->message, &err);
		}
		if (rc == TAU_OK && request->timeout_ms != 0) {
			rc = add_uint(doc, root, "timeout", request->timeout_ms, &err);
		}
		break;
	case TAU_EXTENSION_UI_INPUT:
		if (rc == TAU_OK) {
			rc = add_str(doc, root, "title", request->title, &err);
		}
		if (rc == TAU_OK && request->placeholder != NULL) {
			rc = add_str(doc, root, "placeholder", request->placeholder, &err);
		}
		if (rc == TAU_OK && request->timeout_ms != 0) {
			rc = add_uint(doc, root, "timeout", request->timeout_ms, &err);
		}
		break;
	case TAU_EXTENSION_UI_EDITOR:
		if (rc == TAU_OK) {
			rc = add_str(doc, root, "title", request->title, &err);
		}
		if (rc == TAU_OK && request->prefill != NULL) {
			rc = add_str(doc, root, "prefill", request->prefill, &err);
		}
		break;
	case TAU_EXTENSION_UI_NOTIFY:
		if (rc == TAU_OK) {
			rc = add_str(doc, root, "message", request->message, &err);
		}
		if (rc == TAU_OK) {
			const char *level = "info";

			if (request->level == TAU_EXTENSION_UI_WARNING) {
				level = "warning";
			} else if (request->level == TAU_EXTENSION_UI_ERROR) {
				level = "error";
			}
			rc = add_str(doc, root, "notifyType", level, &err);
		}
		break;
	case TAU_EXTENSION_UI_SET_STATUS:
		if (rc == TAU_OK) {
			rc = add_str(doc, root, "statusKey", request->key, &err);
		}
		if (rc == TAU_OK && request->text != NULL) {
			rc = add_str(doc, root, "statusText", request->text, &err);
		}
		break;
	case TAU_EXTENSION_UI_SET_WIDGET:
		if (rc == TAU_OK) {
			rc = add_str(doc, root, "widgetKey", request->key, &err);
		}
		if (rc == TAU_OK && request->lines != NULL) {
			rc = add_str_array(doc, root, "widgetLines", request->lines, request->line_count,
							   &err);
		}
		if (rc == TAU_OK && request->lines != NULL) {
			rc = add_str(doc, root, "widgetPlacement",
						 request->above_editor ? "aboveEditor" : "belowEditor", &err);
		}
		break;
	case TAU_EXTENSION_UI_SET_TITLE:
		if (rc == TAU_OK) {
			rc = add_str(doc, root, "title", request->title, &err);
		}
		break;
	case TAU_EXTENSION_UI_SET_EDITOR_TEXT:
		if (rc == TAU_OK) {
			rc = add_str(doc, root, "text", request->text, &err);
		}
		break;
	default:
		rc = TAU_ERR_INVALID;
		tau_err_set(&err, TAU_ERR_INVALID, "rpc", "unknown extension UI method");
		break;
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, &err);
	}
	yyjson_mut_doc_free(doc);
	if (rc != TAU_OK) {
		rpc_ui_mark_failure(state, &err);
		rpc_ui_set_public_error(error, &err);
		return (tau_status)rc;
	}
	if (!dialog) {
		return TAU_STATUS_OK;
	}
	rc = rpc_ui_wait(state, id, request->timeout_ms, response, &err);
	if (rc != TAU_OK) {
		rpc_ui_mark_failure(state, &err);
		rpc_ui_set_public_error(error, &err);
		return (tau_status)rc;
	}
	return TAU_STATUS_OK;
}

static int send_bash_execution_update(const char *id, const char *delta, size_t len,
									  tau_err *err) {
	yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
	yyjson_mut_val *root = doc != NULL ? yyjson_mut_obj(doc) : NULL;
	int rc;

	if (doc == NULL || root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building bash update");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	rc = add_str(doc, root, "type", "bash_execution_update", err);
	if (rc == TAU_OK && id != NULL) {
		rc = add_str(doc, root, "id", id, err);
	}
	if (rc == TAU_OK &&
		!yyjson_mut_obj_add_strn(doc, root, "delta", delta != NULL ? delta : "", len)) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building bash update");
		rc = TAU_ERR_NOMEM;
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static yyjson_mut_doc *response_new(const char *id, const char *command, bool success,
									tau_err *err) {
	yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
	yyjson_mut_val *root;
	int rc;

	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building response");
		return NULL;
	}
	root = yyjson_mut_obj(doc);
	if (root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building response");
		return NULL;
	}
	yyjson_mut_doc_set_root(doc, root);
	rc = TAU_OK;
	if (id != NULL) {
		rc = add_str(doc, root, "id", id, err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, root, "type", "response", err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, root, "command", command != NULL ? command : "", err);
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, root, "success", success, err);
	}
	if (rc != TAU_OK) {
		yyjson_mut_doc_free(doc);
		return NULL;
	}
	return doc;
}

static int send_ok(const char *id, const char *command, tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, command, true, err);
	int rc;

	if (doc == NULL) {
		return err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	rc = send_doc(doc, err);
	yyjson_mut_doc_free(doc);
	return rc;
}

static int send_error(const char *id, const char *command, const char *message, tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, command, false, err);
	yyjson_mut_val *root;
	int rc;

	if (doc == NULL) {
		return err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	rc = add_str(doc, root, "error", message != NULL ? message : "unknown error", err);
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int send_null_data(const char *id, const char *command, tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, command, true, err);
	yyjson_mut_val *root;
	int rc;

	if (doc == NULL) {
		return err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	rc = add_null(doc, root, "data", err);
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int send_raw_data(const char *id, const char *command, const char *json,
						 tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, command, true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *raw;
	int rc;

	if (doc == NULL) {
		return err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	raw = yyjson_mut_rawncpy(doc, json, strlen(json));
	if (raw == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory copying JSON");
		return TAU_ERR_NOMEM;
	}
	rc = add_val(doc, root, "data", raw, err);
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static yyjson_mut_val *model_value(yyjson_mut_doc *doc, const tau_ai_model_spec *spec,
								   const tau_ai_model *info, tau_err *err) {
	yyjson_mut_val *obj = yyjson_mut_obj(doc);
	yyjson_mut_val *input;
	yyjson_mut_val *cost;
	const char *name;
	const char *api;
	const char *base_url;
	uint32_t context_window = 128000;
	uint32_t max_tokens = 0;
	bool reasoning = false;
	bool images = false;
	int rc;

	if (obj == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building model");
		return NULL;
	}
	if (info != NULL) {
		name = info->name;
		api = info->api;
		base_url = info->base_url;
		context_window = info->context_window;
		max_tokens = info->max_tokens;
		reasoning = info->reasoning;
		images = info->supports_images;
	} else {
		name = strcmp(spec->provider, "faux") == 0 ? "Faux" : spec->id;
		api = strcmp(spec->provider, "faux") == 0 ? "faux" : "";
		base_url = "";
	}
	rc = add_str(doc, obj, "provider", spec->provider, err);
	if (rc == TAU_OK) {
		rc = add_str(doc, obj, "id", spec->id, err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, obj, "name", name, err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, obj, "api", api, err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, obj, "baseUrl", base_url, err);
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, obj, "reasoning", reasoning, err);
	}
	if (rc == TAU_OK) {
		input = yyjson_mut_arr(doc);
		if (input == NULL || !yyjson_mut_arr_add_str(doc, input, "text") ||
			(images && !yyjson_mut_arr_add_str(doc, input, "image"))) {
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building model");
			return NULL;
		}
		rc = add_val(doc, obj, "input", input, err);
	}
	if (rc == TAU_OK) {
		cost = yyjson_mut_obj(doc);
		if (cost == NULL ||
			!yyjson_mut_obj_add_real(doc, cost, "input", 0.0) ||
			!yyjson_mut_obj_add_real(doc, cost, "output", 0.0) ||
			!yyjson_mut_obj_add_real(doc, cost, "cacheRead", 0.0) ||
			!yyjson_mut_obj_add_real(doc, cost, "cacheWrite", 0.0)) {
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building model");
			return NULL;
		}
		rc = add_val(doc, obj, "cost", cost, err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, obj, "contextWindow", context_window, err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, obj, "maxTokens", max_tokens, err);
	}
	if (rc != TAU_OK) {
		return NULL;
	}
	return obj;
}

static bool spec_matches(const tau_ai_model_spec *spec, const char *provider, const char *id) {
	return strcmp(spec->provider, provider) == 0 && strcmp(spec->id, id) == 0;
}

static bool current_in_catalog(const rpc_state *state) {
	size_t i;

	for (i = 0; i < tau_ai_catalog_count(); i++) {
		const tau_ai_model *info = tau_ai_catalog_at(i);

		if (spec_matches(&state->runtime->spec, info->provider, info->id)) {
			return true;
		}
	}
	return false;
}

static bool current_is_faux(const rpc_state *state) {
	return strcmp(state->runtime->spec.provider, "faux") == 0;
}

static bool catalog_has_faux(void) {
	size_t i;

	for (i = 0; i < tau_ai_catalog_count(); i++) {
		const tau_ai_model *info = tau_ai_catalog_at(i);

		if (strcmp(info->provider, "faux") == 0 && strcmp(info->id, "faux") == 0) {
			return true;
		}
	}
	return false;
}

static bool model_has_auth(rpc_state *state, const char *provider,
						   const tau_ai_model *info) {
	tau_ai_auth probe;
	tau_err probe_err;
	bool available;

	if (strcmp(provider, "faux") == 0) {
		return true;
	}
	/* Custom models carry their own key; "" means keyless (local server). */
	if (info != NULL && info->api_key != NULL) {
		return true;
	}
	if (state->runtime->no_auth) {
		return true;
	}
	tau_ai_auth_init(&probe);
	tau_err_clear(&probe_err);
	available = tau_ai_auth_resolve_default(&probe, provider, state->runtime->api_key_opt,
											&probe_err) == TAU_OK;
	tau_ai_auth_free(&probe);
	return available;
}

static void spec_from_info(tau_ai_model_spec *spec, const tau_ai_model *info) {
	memset(spec, 0, sizeof(*spec));
	(void)snprintf(spec->provider, sizeof(spec->provider), "%s", info->provider);
	(void)snprintf(spec->id, sizeof(spec->id), "%s", info->id);
}

static size_t available_model_count(rpc_state *state) {
	size_t count = 0;
	size_t i;

	for (i = 0; i < tau_ai_catalog_count(); i++) {
		const tau_ai_model *info = tau_ai_catalog_at(i);

		if (spec_matches(&state->runtime->spec, info->provider, info->id) ||
			model_has_auth(state, info->provider, info)) {
			count++;
		}
	}
	if (!current_in_catalog(state)) {
		count++;
	}
	if (!current_is_faux(state) && !catalog_has_faux()) {
		count++;
	}
	return count;
}

static bool available_model_at(rpc_state *state, size_t index, tau_ai_model_spec *spec,
							   const tau_ai_model **info) {
	size_t i;

	for (i = 0; i < tau_ai_catalog_count(); i++) {
		const tau_ai_model *candidate = tau_ai_catalog_at(i);

		if (!spec_matches(&state->runtime->spec, candidate->provider, candidate->id) &&
			!model_has_auth(state, candidate->provider, candidate)) {
			continue;
		}
		if (index == 0) {
			spec_from_info(spec, candidate);
			*info = candidate;
			return true;
		}
		index--;
	}
	if (!current_in_catalog(state)) {
		if (index == 0) {
			*spec = state->runtime->spec;
			*info = state->runtime->model_info;
			return true;
		}
		index--;
	}
	if (!current_is_faux(state) && !catalog_has_faux()) {
		if (index == 0) {
			memset(spec, 0, sizeof(*spec));
			(void)snprintf(spec->provider, sizeof(spec->provider), "%s", "faux");
			(void)snprintf(spec->id, sizeof(spec->id), "%s", "faux");
			*info = NULL;
			return true;
		}
	}
	return false;
}

static int message_text(const tau_ai_message *message, tau_str *out, tau_err *err) {
	size_t i;

	for (i = 0; message != NULL && i < message->content_len; i++) {
		const tau_ai_content *content = &message->content[i];
		int rc;

		if (content->type != TAU_AI_CONTENT_TEXT || content->text == NULL) {
			continue;
		}
		rc = tau_str_append(out, content->text, content->text_len, err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	return TAU_OK;
}

static int expand_rpc_text(const tau_rpc_runtime *runtime, const char *message, tau_str *out,
						   tau_err *err) {
	tau_str skill;
	tau_str prompt;
	const char *text = message;
	bool skill_expanded = false;
	bool prompt_expanded = false;
	int rc;

	tau_str_init(&skill);
	tau_str_init(&prompt);
	rc = tau_skill_expand(text, runtime->skills, &skill, &skill_expanded, err);
	if (rc == TAU_OK && skill_expanded && skill.data != NULL) {
		text = skill.data;
	}
	if (rc == TAU_OK) {
		rc = tau_prompt_expand(text, runtime->prompt_templates, &prompt, &prompt_expanded, err);
	}
	if (rc == TAU_OK && prompt_expanded && prompt.data != NULL) {
		text = prompt.data;
	}
	if (rc == TAU_OK) {
		rc = tau_str_set(out, text != NULL ? text : "", text != NULL ? strlen(text) : 0, err);
	}
	tau_str_free(&skill);
	tau_str_free(&prompt);
	return rc;
}

static const tau_ai_content *queued_text_content(const tau_ai_message *message) {
	size_t i;

	if (message == NULL) {
		return NULL;
	}
	for (i = 0; i < message->content_len; i++) {
		if (message->content[i].type == TAU_AI_CONTENT_TEXT) {
			return &message->content[i];
		}
	}
	return NULL;
}

static void rpc_queue_clear(tau_vec *queue) {
	size_t i;

	for (i = 0; i < queue->len; i++) {
		tau_ai_message *item = (tau_ai_message *)tau_vec_at(queue, i);

		tau_ai_message_free(item);
	}
	tau_vec_clear(queue);
}

static void rpc_queue_free(tau_vec *queue) {
	rpc_queue_clear(queue);
	tau_vec_free(queue);
}

static int rpc_queue_push(tau_vec *queue, tau_ai_message *message, tau_err *err) {
	tau_ai_message *slot = (tau_ai_message *)tau_vec_push(queue, err);

	if (slot == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	*slot = *message;
	memset(message, 0, sizeof(*message));
	return TAU_OK;
}

static void rpc_queue_remove_last(tau_vec *queue) {
	tau_ai_message *item;

	if (queue == NULL || queue->len == 0) {
		return;
	}
	item = (tau_ai_message *)tau_vec_at(queue, queue->len - 1);
	tau_ai_message_free(item);
	queue->len--;
}

static bool rpc_queue_remove_text(tau_vec *queue, const char *text, size_t len) {
	tau_ai_message *items;
	size_t i;

	if (queue == NULL || text == NULL) {
		return false;
	}
	items = (tau_ai_message *)queue->data;
	for (i = 0; i < queue->len; i++) {
		const tau_ai_content *content = queued_text_content(&items[i]);
		const char *item_text = content != NULL && content->text != NULL ? content->text : "";

		if ((content != NULL ? content->text_len : 0) == len &&
			memcmp(item_text, text, len) == 0) {
			tau_ai_message_free(&items[i]);
			queue->len--;
			if (i < queue->len) {
				memmove(&items[i], &items[i + 1], (queue->len - i) * sizeof(*items));
				memset(&items[queue->len], 0, sizeof(*items));
			}
			return true;
		}
	}
	return false;
}

static int queue_to_array(yyjson_mut_doc *doc, const tau_vec *queue, yyjson_mut_val **out,
						  tau_err *err) {
	yyjson_mut_val *array = yyjson_mut_arr(doc);
	size_t i;

	if (array == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building queue");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; i < queue->len; i++) {
		const tau_ai_message *item = (const tau_ai_message *)tau_vec_at(queue, i);
		const tau_ai_content *content = queued_text_content(item);
		const char *text = content != NULL && content->text != NULL ? content->text : "";

		if (!yyjson_mut_arr_add_strcpy(doc, array, text)) {
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building queue");
			return TAU_ERR_NOMEM;
		}
	}
	*out = array;
	return TAU_OK;
}

static int send_queue_update(const rpc_state *state, tau_err *err) {
	yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
	yyjson_mut_val *root;
	yyjson_mut_val *steering = NULL;
	yyjson_mut_val *follow_up = NULL;
	int rc;

	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building queue event");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	if (root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building queue event");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	rc = add_str(doc, root, "type", "queue_update", err);
	if (rc == TAU_OK) {
		rc = queue_to_array(doc, &state->steering, &steering, err);
	}
	if (rc == TAU_OK) {
		rc = queue_to_array(doc, &state->follow_up, &follow_up, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "steering", steering, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "followUp", follow_up, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int rpc_consume_queued_message(rpc_state *state, const tau_ai_message *message,
									  tau_err *err) {
	const tau_ai_content *content = NULL;
	size_t i;

	if (state == NULL || message == NULL || message->role != TAU_AI_ROLE_USER) {
		return TAU_OK;
	}
	for (i = 0; i < message->content_len; i++) {
		if (message->content[i].type == TAU_AI_CONTENT_TEXT) {
			content = &message->content[i];
			break;
		}
	}
	if (content == NULL || content->text == NULL) {
		return TAU_OK;
	}
	if (rpc_queue_remove_text(&state->steering, content->text, content->text_len) ||
		rpc_queue_remove_text(&state->follow_up, content->text, content->text_len)) {
		return send_queue_update(state, err);
	}
	return TAU_OK;
}

static const char *effective_thinking(const rpc_state *state) {
	return state->runtime->spec.has_thinking ? state->runtime->spec.thinking : "off";
}

static bool model_reasoning(const rpc_state *state) {
	return state->runtime->model_info != NULL && state->runtime->model_info->reasoning;
}

static bool thinking_available(const rpc_state *state, const char *level) {
	if (level == NULL) {
		return false;
	}
	if (strcmp(level, "off") == 0) {
		return true;
	}
	return model_reasoning(state) && tau_ai_thinking_level_valid(level);
}

static int compaction_provider(tau_rpc_runtime *runtime, tau_ai_provider *out, tau_err *err) {
	int rc;

	if (runtime == NULL || out == NULL || runtime->provider == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "rpc", "invalid compaction provider");
		return TAU_ERR_INVALID;
	}
	if (!runtime->use_faux) {
		*out = *runtime->provider;
		return TAU_OK;
	}
	if (runtime->compaction_faux == NULL || runtime->compaction_faux_ready == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "rpc", "missing faux compaction state");
		return TAU_ERR_INVALID;
	}
	if (!*runtime->compaction_faux_ready) {
		tau_ai_faux_init(runtime->compaction_faux);
		*runtime->compaction_faux_ready = true;
		rc = tau_ai_faux_set_text(runtime->compaction_faux, "Compaction summary.",
								  strlen("Compaction summary."), err);
		if (rc != TAU_OK) {
			return rc;
		}
	}
	*out = tau_ai_provider_faux(runtime->compaction_faux);
	return TAU_OK;
}

static int send_event_doc(yyjson_mut_doc *doc, tau_err *err) {
	int rc = send_doc(doc, err);

	yyjson_mut_doc_free(doc);
	return rc;
}

static int send_compaction_start(const char *reason, tau_err *err) {
	yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
	yyjson_mut_val *root;
	int rc;

	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	if (root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	rc = add_str(doc, root, "type", "compaction_start", err);
	if (rc == TAU_OK) {
		rc = add_str(doc, root, "reason", reason, err);
	}
	if (rc != TAU_OK) {
		yyjson_mut_doc_free(doc);
		return rc;
	}
	return send_event_doc(doc, err);
}

static int send_compaction_end(const char *reason, const tau_compaction_result *result,
							   const char *error_message, tau_err *err) {
	yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
	yyjson_mut_val *root;
	tau_str result_json;
	int rc;

	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	if (root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	tau_str_init(&result_json);
	rc = add_str(doc, root, "type", "compaction_end", err);
	if (rc == TAU_OK) {
		rc = add_str(doc, root, "reason", reason, err);
	}
	if (rc == TAU_OK && result != NULL && result->applied) {
		rc = tau_compaction_result_to_json(result, &result_json, err);
		if (rc == TAU_OK) {
			yyjson_mut_val *raw =
				yyjson_mut_rawncpy(doc, result_json.data, result_json.len);

			if (raw == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building event");
				rc = TAU_ERR_NOMEM;
			} else {
				rc = add_val(doc, root, "result", raw, err);
			}
		}
	} else if (rc == TAU_OK) {
		rc = add_null(doc, root, "result", err);
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, root, "aborted", false, err);
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, root, "willRetry", false, err);
	}
	if (rc == TAU_OK && error_message != NULL) {
		rc = add_str(doc, root, "errorMessage", error_message, err);
	}
	tau_str_free(&result_json);
	if (rc != TAU_OK) {
		yyjson_mut_doc_free(doc);
		return rc;
	}
	return send_event_doc(doc, err);
}

static int send_agent_settled(bool aborted, tau_err *err) {
	yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
	yyjson_mut_val *root;
	int rc;

	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	if (root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	rc = add_str(doc, root, "type", "agent_settled", err);
	if (rc == TAU_OK) {
		rc = add_bool(doc, root, "aborted", aborted, err);
	}
	if (rc != TAU_OK) {
		yyjson_mut_doc_free(doc);
		return rc;
	}
	return send_event_doc(doc, err);
}

static int send_session_info_changed(const char *name, tau_err *err) {
	yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
	yyjson_mut_val *root;
	int rc;

	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	if (root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	rc = add_str(doc, root, "type", "session_info_changed", err);
	if (rc == TAU_OK) {
		if (name != NULL) {
			rc = add_str(doc, root, "name", name, err);
		} else {
			rc = add_null(doc, root, "name", err);
		}
	}
	if (rc != TAU_OK) {
		yyjson_mut_doc_free(doc);
		return rc;
	}
	return send_event_doc(doc, err);
}

static int send_thinking_changed(const char *level, tau_err *err) {
	yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
	yyjson_mut_val *root;
	int rc;

	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	root = yyjson_mut_obj(doc);
	if (root == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building event");
		return TAU_ERR_NOMEM;
	}
	yyjson_mut_doc_set_root(doc, root);
	rc = add_str(doc, root, "type", "thinking_level_changed", err);
	if (rc == TAU_OK) {
		rc = add_str(doc, root, "level", level, err);
	}
	if (rc != TAU_OK) {
		yyjson_mut_doc_free(doc);
		return rc;
	}
	return send_event_doc(doc, err);
}

static void rpc_event_cb(const tau_agent_event *event, void *ctx) {
	rpc_event_output *out = (rpc_event_output *)ctx;
	tau_str json;
	tau_err err;
	int rc;

	if (out == NULL || out->failed || event == NULL) {
		return;
	}
	tau_str_init(&json);
	tau_err_clear(&err);
	rc = tau_agent_event_to_json(event, &json, &err);
	if (rc != TAU_OK) {
		out->failed = true;
		out->error = err;
		tau_str_free(&json);
		return;
	}
	rc = write_line(json.data, json.len, &err);
	if (rc != TAU_OK) {
		out->failed = true;
		out->error = err;
		tau_str_free(&json);
		return;
	}
	if (event->type == TAU_AGENT_EVENT_MESSAGE_END && event->message != NULL) {
		rc = tau_session_append_message(out->session, event->message, NULL, &err);
		if (rc != TAU_OK) {
			out->failed = true;
			out->error = err;
		}
	}
	if (!out->failed && event->type == TAU_AGENT_EVENT_MESSAGE_START) {
		rc = rpc_consume_queued_message(out->state, event->message, &err);
		if (rc != TAU_OK) {
			out->failed = true;
			out->error = err;
		}
	}
	tau_str_free(&json);
	if (!out->failed) {
		if (rpc_stop_signal != 0 && out->agent != NULL) {
			tau_agent_abort(out->agent);
		}
		rpc_drain_controls(out);
	}
}

static int run_compaction(rpc_state *state, const char *custom_instructions,
						  bool require_plan, tau_compaction_result *result,
						  tau_err *err) {
	tau_ai_provider provider;
	tau_compaction_options options;
	int rc;

	rc = compaction_provider(state->runtime, &provider, err);
	if (rc != TAU_OK) {
		return rc;
	}
	memset(&options, 0, sizeof(options));
	options.provider = &provider;
	options.base_url = state->runtime->base_url;
	options.api_key = state->runtime->api_key;
	options.provider_id = state->runtime->spec.provider;
	options.model_id = state->runtime->spec.id;
	options.thinking_level = state->runtime->spec.has_thinking ? state->runtime->spec.thinking : NULL;
	options.custom_instructions = custom_instructions;
	options.keep_recent_tokens = state->runtime->settings->compaction_keep_recent_tokens;
	options.require_plan = require_plan;
	return tau_compaction_run(state->runtime->session, &options, result, err);
}

static int compact_before_prompt(rpc_state *state, tau_err *err) {
	tau_compaction_plan plan;
	size_t context_window =
		state->runtime->model_info != NULL && state->runtime->model_info->context_window != 0
			? (size_t)state->runtime->model_info->context_window
			: (size_t)TAU_COMPACTION_DEFAULT_CONTEXT_WINDOW;
	int rc;

	if (!state->runtime->settings->compaction_enabled) {
		return TAU_OK;
	}
	tau_compaction_plan_init(&plan);
	rc = tau_compaction_plan_session(state->runtime->session,
									 state->runtime->settings->compaction_keep_recent_tokens,
									 &plan, err);
	if (rc == TAU_OK && plan.valid &&
		tau_compaction_should_compact(plan.tokens_before, context_window,
									  state->runtime->settings)) {
		tau_compaction_result result;

		rc = send_compaction_start("threshold", err);
		if (rc == TAU_OK) {
			tau_compaction_result_init(&result);
			rc = run_compaction(state, NULL, false, &result, err);
			{
				int end_rc = send_compaction_end(
					"threshold", &result,
					rc == TAU_OK ? NULL : error_text(err, "automatic compaction failed"), err);

				if (end_rc != TAU_OK && rc == TAU_OK) {
					rc = end_rc;
				}
			}
			tau_compaction_result_free(&result);
		}
	}
	tau_compaction_plan_free(&plan);
	return rc;
}

static int send_disposition(const char *id, const char *command, const char *disposition,
							tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, command, true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	int rc;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	if (data == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building response");
		return TAU_ERR_NOMEM;
	}
	rc = add_str(doc, data, "disposition", disposition, err);
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int send_prompt_started(const char *id, tau_err *err) {
	return send_disposition(id, "prompt", "started", err);
}

static int send_prompt_handled(const char *id, tau_err *err) {
	return send_disposition(id, "prompt", "handled", err);
}

static yyjson_val *rpc_images_value(const tau_json *json) {
	yyjson_doc *doc = json != NULL ? (yyjson_doc *)json->doc : NULL;
	yyjson_val *root = doc != NULL ? yyjson_doc_get_root(doc) : NULL;
	yyjson_val *images = root != NULL && yyjson_is_obj(root) ? yyjson_obj_get(root, "images") : NULL;

	return images != NULL && yyjson_is_null(images) ? NULL : images;
}

static bool rpc_has_images(const tau_json *json) {
	yyjson_val *images = rpc_images_value(json);

	return images != NULL && yyjson_is_arr(images) && yyjson_arr_size(images) != 0;
}

static const char *rpc_object_str(yyjson_val *obj, const char *key) {
	yyjson_val *value = obj != NULL ? yyjson_obj_get(obj, key) : NULL;

	return value != NULL && yyjson_is_str(value) ? yyjson_get_str(value) : NULL;
}

static void rpc_image_options(const tau_ai_model *model, tau_image_resize_options *options) {
	tau_image_resize_options_init(options);
	if (model == NULL) {
		return;
	}
	if (model->image_max_width != 0) {
		options->max_width = model->image_max_width;
	}
	if (model->image_max_height != 0) {
		options->max_height = model->image_max_height;
	}
	if (model->image_max_bytes != 0) {
		options->max_bytes = model->image_max_bytes;
	}
	if (model->image_jpeg_quality != 0) {
		options->jpeg_quality = model->image_jpeg_quality;
	}
}

static int append_image_hint(tau_str *hints, const char *hint, tau_err *err) {
	if (hint == NULL || hint[0] == '\0') {
		return TAU_OK;
	}
	if (hints->len != 0) {
		if (tau_str_append_cstr(hints, "\n", err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	return tau_str_append_cstr(hints, hint, err);
}

static int parse_rpc_images(const tau_json *json, const tau_ai_model *model,
							tau_ai_content *text_content, tau_ai_message *message,
							tau_err *err) {
	yyjson_val *images = rpc_images_value(json);
	tau_image_resize_options options;
	tau_str hints;
	size_t count;
	size_t i;
	int rc = TAU_OK;

	if (images == NULL) {
		return TAU_OK;
	}
	if (!yyjson_is_arr(images)) {
		tau_err_set(err, TAU_ERR_INVALID, "rpc", "images must be an array");
		return TAU_ERR_INVALID;
	}
	rpc_image_options(model, &options);
	tau_str_init(&hints);
	count = yyjson_arr_size(images);
	for (i = 0; i < count; i++) {
		yyjson_val *item = yyjson_arr_get(images, i);
		const char *type;
		const char *data;
		const char *mime;
		tau_buf decoded;
		tau_image_result processed;
		tau_ai_content *content;

		if (!yyjson_is_obj(item)) {
			tau_err_set(err, TAU_ERR_INVALID, "rpc", "image content must be an object");
			rc = TAU_ERR_INVALID;
			break;
		}
		type = rpc_object_str(item, "type");
		data = rpc_object_str(item, "data");
		mime = rpc_object_str(item, "mimeType");
		if (type == NULL || strcmp(type, "image") != 0) {
			tau_err_set(err, TAU_ERR_INVALID, "rpc", "image content must have type 'image'");
			rc = TAU_ERR_INVALID;
			break;
		}
		if (data == NULL) {
			tau_err_set(err, TAU_ERR_INVALID, "rpc", "image data is required");
			rc = TAU_ERR_INVALID;
			break;
		}
		if (mime == NULL || mime[0] == '\0') {
			tau_err_set(err, TAU_ERR_INVALID, "rpc", "image mimeType is required");
			rc = TAU_ERR_INVALID;
			break;
		}
		tau_buf_init(&decoded);
		tau_image_result_init(&processed);
		rc = tau_base64_decode(data, strlen(data), &decoded, err);
		if (rc != TAU_OK) {
			tau_buf_free(&decoded);
			break;
		}
		rc = tau_image_process(decoded.data, decoded.len, mime, &options, &processed, err);
		tau_buf_free(&decoded);
		if (rc != TAU_OK) {
			tau_str omitted;
			int hint_rc;

			tau_str_init(&omitted);
			hint_rc = tau_str_append_cstr(&omitted, "[Image omitted: ", err);
			if (hint_rc == TAU_OK) {
				hint_rc = tau_str_append_cstr(
					&omitted, err != NULL ? err->message : "invalid image", err);
			}
			if (hint_rc == TAU_OK) {
				hint_rc = tau_str_append_cstr(&omitted, "]", err);
			}
			if (hint_rc == TAU_OK) {
				hint_rc = append_image_hint(&hints, omitted.data, err);
			}
			tau_str_free(&omitted);
			if (hint_rc != TAU_OK) {
				rc = hint_rc;
				break;
			}
			tau_err_clear(err);
			rc = TAU_OK;
			continue;
		}
		content = tau_ai_message_add(message, TAU_AI_CONTENT_IMAGE, err);
		if (content == NULL) {
			rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		} else {
			rc = tau_ai_content_set_image(content, processed.mime_type, processed.data,
										  processed.data_len, err);
		}
		if (rc == TAU_OK) {
			rc = append_image_hint(&hints, processed.hint, err);
		}
		tau_image_result_free(&processed);
		if (rc != TAU_OK) {
			break;
		}
	}
	if (rc == TAU_OK && hints.len != 0) {
		tau_str combined;
		tau_str_init(&combined);
		if (text_content->text_len != 0) {
			rc = tau_str_append(&combined, text_content->text, text_content->text_len, err);
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(&combined, "\n\n", err);
			}
		}
		if (rc == TAU_OK) {
			rc = tau_str_append(&combined, hints.data, hints.len, err);
		}
		if (rc == TAU_OK) {
			rc = tau_ai_content_set_text(text_content, combined.data != NULL ? combined.data : "",
										 combined.len, err);
		}
		tau_str_free(&combined);
	}
	tau_str_free(&hints);
	return rc;
}

static int make_queued_message(const tau_str *text, const tau_json *json,
							   const tau_ai_model *model, tau_ai_message *message,
							   tau_err *err) {
	tau_ai_content *content;
	int rc;

	tau_ai_message_init(message, TAU_AI_ROLE_USER, (int64_t)tau_wall_ms());
	content = tau_ai_message_add(message, TAU_AI_CONTENT_TEXT, err);
	if (content == NULL) {
		tau_ai_message_free(message);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	rc = tau_ai_content_set_text(content, text->data != NULL ? text->data : "", text->len, err);
	if (rc == TAU_OK) {
		rc = parse_rpc_images(json, model, content, message, err);
	}
	if (rc != TAU_OK) {
		tau_ai_message_free(message);
		return rc;
	}
	return TAU_OK;
}

static int enqueue_pending_messages(tau_agent *agent, const tau_vec *queue, bool steering,
									tau_err *err) {
	size_t i;

	for (i = 0; i < queue->len; i++) {
		const tau_ai_message *message = (const tau_ai_message *)tau_vec_at(queue, i);
		int rc = steering ? tau_agent_steer(agent, message, err)
						  : tau_agent_follow_up(agent, message, err);

		if (rc != TAU_OK) {
			return rc;
		}
	}
	return TAU_OK;
}

static int rpc_run_prompt_message(rpc_state *state, const char *id,
								   const tau_ai_message *prompt_message, tau_err *err) {
	tau_ai_message *history = NULL;
	size_t history_len = 0;
	tau_agent_config config;
	tau_agent *agent = NULL;
	bool responded = false;
	bool aborted = false;
	rpc_event_output out;
	int rc;

	memset(&out, 0, sizeof(out));
	out.state = state;
	out.input = state->input;
	out.session = state->runtime->session;
	memset(&config, 0, sizeof(config));
	config.provider = state->runtime->provider;
	config.base_url = state->runtime->base_url;
	config.api_key = state->runtime->api_key;
	config.model = state->runtime->spec.id;
	config.system_prompt = state->runtime->system_prompt;
	config.tools = state->runtime->tool_list;
	config.tool_len = state->runtime->tool_count;
	config.tool_mode = TAU_AGENT_TOOL_PARALLEL;
	config.steering_mode = state->steering_mode;
	config.follow_up_mode = state->follow_up_mode;
	config.max_tokens = state->runtime->max_tokens;
	config.thinking_level = state->runtime->spec.has_thinking ? state->runtime->spec.thinking : NULL;
	config.on_event = rpc_event_cb;
	config.event_ctx = &out;

	agent = tau_agent_new(&config, err);
	if (agent == NULL) {
		return send_error(id, "prompt", error_text(err, "failed to create agent"), err);
	}
	out.agent = agent;
	state->ui_agent = agent;
	state->ui_out = &out;
	state->ui_cancel = false;
	rc = tau_session_active_messages(state->runtime->session, &history, &history_len, err);
	if (rc == TAU_OK && history_len != 0) {
		rc = tau_agent_append_messages(agent, history, history_len, err);
	}
	tau_session_active_messages_free(history, history_len);
	if (rc == TAU_OK) {
		rc = enqueue_pending_messages(agent, &state->steering, true, err);
		if (rc == TAU_OK) {
			rpc_queue_clear(&state->steering);
		}
	}
	if (rc == TAU_OK) {
		rc = enqueue_pending_messages(agent, &state->follow_up, false, err);
		if (rc == TAU_OK) {
			rpc_queue_clear(&state->follow_up);
		}
	}
	if (rc == TAU_OK) {
		state->streaming = true;
		rc = send_prompt_started(id, err);
		responded = rc == TAU_OK;
		if (rc != TAU_OK) {
			state->streaming = false;
		}
	}
	if (rc == TAU_OK) {
		rc = tau_agent_prompt_message(agent, prompt_message, err);
	}
	state->streaming = false;
	aborted = tau_agent_aborted(agent);
	state->ui_agent = NULL;
	state->ui_out = NULL;
	state->ui_cancel = false;
	tau_agent_free(agent);
	if (out.failed) {
		if (out.error.code != TAU_OK) {
			*err = out.error;
		} else if (err->code == TAU_OK) {
			tau_err_set(err, TAU_ERR_STATE, "rpc", "failed to append prompt output");
		}
		return TAU_ERR_IO;
	}
	if (!responded) {
		return send_error(id, "prompt", error_text(err, "prompt output failed"), err);
	}
	{
		int settled_rc = send_agent_settled(aborted, err);

		if (settled_rc != TAU_OK) {
			/* The prompt response was already sent; do not emit a second
			 * response for the same id. */
			return TAU_ERR_IO;
		}
	}
	if (rc != TAU_OK) {
		/* The prompt response already reported acceptance. The agent events carry
		 * the run failure; keep the command loop alive. */
		tau_err_clear(err);
	}
	return TAU_OK;
}

static int rpc_prompt_text(rpc_state *state, const char *id, const char *text,
						   const tau_json *json, tau_err *err) {
	tau_ai_message prompt_message;
	tau_str expanded;
	int rc;

	tau_str_init(&expanded);
	rc = expand_rpc_text(state->runtime, text != NULL ? text : "", &expanded, err);
	if (rc != TAU_OK) {
		tau_str_free(&expanded);
		return send_error(id, "prompt", error_text(err, "prompt expansion failed"), err);
	}
	rc = make_queued_message(&expanded, json, state->runtime->model_info, &prompt_message, err);
	if (rc != TAU_OK) {
		tau_str_free(&expanded);
		return send_error(id, "prompt", error_text(err, "invalid prompt input"), err);
	}
	rc = compact_before_prompt(state, err);
	if (rc != TAU_OK) {
		tau_ai_message_free(&prompt_message);
		tau_str_free(&expanded);
		return send_error(id, "prompt", error_text(err, "compaction failed"), err);
	}
	rc = rpc_run_prompt_message(state, id, &prompt_message, err);
	tau_ai_message_free(&prompt_message);
	tau_str_free(&expanded);
	return rc;
}

static int rpc_run_extension_command(rpc_state *state, const char *id,
									 const tau_extension_command *command,
									 const char *args, tau_err *err) {
	tau_extension_command_result *result;
	tau_error command_error;
	rpc_event_output out;
	const char *result_error;
	const char *prompt;
	int rc;

	memset(&out, 0, sizeof(out));
	out.state = state;
	out.input = state->input;
	out.session = state->runtime->session;
	state->ui_out = &out;
	state->ui_agent = NULL;
	state->ui_cancel = false;
	memset(&command_error, 0, sizeof(command_error));
	result = tau_extension_host_execute_command(state->runtime->extension_host,
												 command->name, args, &command_error);
	state->ui_out = NULL;
	state->ui_cancel = false;
	if (out.failed) {
		if (out.error.code != TAU_OK) {
			*err = out.error;
		} else if (err->code == TAU_OK) {
			tau_err_set(err, TAU_ERR_STATE, "rpc",
						"failed to append extension command output");
		}
		tau_extension_command_result_free(result);
		return TAU_ERR_IO;
	}
	if (result == NULL) {
		rc = send_error(id, "prompt",
						command_error.message[0] != '\0' ? command_error.message
														 : "extension command failed",
						err);
		return rc;
	}
	result_error = tau_extension_command_result_error(result);
	if (result_error != NULL && result_error[0] != '\0') {
		rc = send_error(id, "prompt", result_error, err);
		tau_extension_command_result_free(result);
		return rc;
	}
	prompt = tau_extension_command_result_prompt(result);
	if (prompt == NULL || prompt[0] == '\0') {
		tau_extension_command_result_free(result);
		return send_prompt_handled(id, err);
	}
	rc = rpc_prompt_text(state, id, prompt, NULL, err);
	tau_extension_command_result_free(result);
	return rc;
}

static int rpc_prompt(rpc_state *state, const tau_json *json, const char *id, const char *message,
					  tau_err *err) {
	if (state->runtime->extension_host != NULL && message != NULL) {
		const char *command_args = NULL;
		const tau_extension_command *command = tau_extension_host__match_command(
			state->runtime->extension_host, message, &command_args);

		if (command != NULL) {
			return rpc_run_extension_command(state, id, command, command_args, err);
		}
	}
	if ((message == NULL || message[0] == '\0') && !rpc_has_images(json)) {
		return send_error(id, "prompt", "Prompt message cannot be empty", err);
	}
	return rpc_prompt_text(state, id, message, json, err);
}

static int rpc_compact(rpc_state *state, const char *id, const char *custom_instructions,
					   tau_err *err) {
	tau_compaction_result result;
	int rc;

	tau_compaction_result_init(&result);
	rc = send_compaction_start("manual", err);
	if (rc == TAU_OK) {
		rc = run_compaction(state, custom_instructions, true, &result, err);
	}
	{
		int end_rc = send_compaction_end(
			"manual", &result,
			rc == TAU_OK ? NULL : error_text(err, "manual compaction failed"), err);

		if (end_rc != TAU_OK && rc == TAU_OK) {
			rc = end_rc;
		}
	}
	if (rc == TAU_OK) {
		tau_str json;

		tau_str_init(&json);
		rc = tau_compaction_result_to_json(&result, &json, err);
		if (rc == TAU_OK) {
			rc = send_raw_data(id, "compact", json.data, err);
		}
		tau_str_free(&json);
	} else if (rc != TAU_ERR_IO) {
		rc = send_error(id, "compact", error_text(err, "compaction failed"), err);
	}
	tau_compaction_result_free(&result);
	return rc;
}

static int rpc_get_state(rpc_state *state, const char *id, tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, "get_state", true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	yyjson_mut_val *model;
	size_t message_count = 0;
	const char *session_path;
	int rc;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	model = model_value(doc, &state->runtime->spec, state->runtime->model_info, err);
	rc = model != NULL && data != NULL ? TAU_OK : TAU_ERR_NOMEM;
	if (rc != TAU_OK && err->code == TAU_OK) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building state");
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, data, "model", model, err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, data, "thinkingLevel", effective_thinking(state), err);
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, data, "isStreaming", state->streaming, err);
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, data, "isCompacting", false, err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, data, "steeringMode",
					 state->steering_mode == TAU_AGENT_QUEUE_ALL ? "all" : "one-at-a-time",
					 err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, data, "followUpMode",
					 state->follow_up_mode == TAU_AGENT_QUEUE_ALL ? "all" : "one-at-a-time",
					 err);
	}
	session_path = tau_session_path(state->runtime->session);
	if (rc == TAU_OK) {
		if (session_path != NULL) {
			rc = add_str(doc, data, "sessionFile", session_path, err);
		} else {
			rc = add_null(doc, data, "sessionFile", err);
		}
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, data, "sessionId", tau_session_id(state->runtime->session), err);
	}
	if (rc == TAU_OK) {
		const char *session_name = tau_session_name(state->runtime->session);

		if (session_name != NULL) {
			rc = add_str(doc, data, "sessionName", session_name, err);
		} else {
			rc = add_null(doc, data, "sessionName", err);
		}
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, data, "autoCompactionEnabled",
					  state->runtime->settings->compaction_enabled, err);
	}
	if (rc == TAU_OK) {
		rc = tau_session_active_message_count(state->runtime->session, &message_count, err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, data, "messageCount", (uint64_t)message_count, err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, data, "pendingMessageCount",
					  (uint64_t)(state->steering.len + state->follow_up.len), err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int rpc_get_messages(rpc_state *state, const char *id, tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, "get_messages", true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	tau_str messages_json;
	int rc;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	if (data == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building messages");
		return TAU_ERR_NOMEM;
	}
	tau_str_init(&messages_json);
	rc = tau_session_active_messages_json(state->runtime->session, &messages_json, err);
	if (rc == TAU_OK) {
		yyjson_mut_val *raw =
			yyjson_mut_rawncpy(doc, messages_json.data, messages_json.len);

		if (raw == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building messages");
			rc = TAU_ERR_NOMEM;
		} else {
			rc = add_val(doc, data, "messages", raw, err);
		}
	}
	tau_str_free(&messages_json);
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int rpc_get_last_assistant_text(rpc_state *state, const char *id, tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, "get_last_assistant_text", true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	tau_ai_message *messages = NULL;
	size_t message_len = 0;
	tau_str text;
	bool found = false;
	size_t i;
	int rc;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	tau_str_init(&text);
	rc = tau_session_active_messages(state->runtime->session, &messages, &message_len, err);
	for (i = message_len; rc == TAU_OK && i > 0; i--) {
		const tau_ai_message *message = &messages[i - 1];
		size_t j;

		if (message->role != TAU_AI_ROLE_ASSISTANT) {
			continue;
		}
		for (j = 0; j < message->content_len; j++) {
			const tau_ai_content *content = &message->content[j];

			if (content->type == TAU_AI_CONTENT_TEXT && content->text != NULL) {
				rc = tau_str_append(&text, content->text, content->text_len, err);
				if (rc != TAU_OK) {
					break;
				}
			}
		}
		found = true;
		break;
	}
	tau_session_active_messages_free(messages, message_len);
	if (rc == TAU_OK && data == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building response");
		rc = TAU_ERR_NOMEM;
	}
	if (rc == TAU_OK) {
		if (found) {
			rc = add_str(doc, data, "text", text.data, err);
		} else {
			rc = add_null(doc, data, "text", err);
		}
	}
	tau_str_free(&text);
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int rpc_get_session_stats(rpc_state *state, const char *id, tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, "get_session_stats", true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	yyjson_mut_val *tokens;
	tau_session_stats stats;
	const char *session_path;
	int rc;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	memset(&stats, 0, sizeof(stats));
	rc = tau_session_stats_get(state->runtime->session, &stats, err);
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	tokens = yyjson_mut_obj(doc);
	if (rc == TAU_OK && (data == NULL || tokens == NULL)) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building stats");
		rc = TAU_ERR_NOMEM;
	}
	session_path = tau_session_path(state->runtime->session);
	if (rc == TAU_OK) {
		if (session_path != NULL) {
			rc = add_str(doc, data, "sessionFile", session_path, err);
		} else {
			rc = add_null(doc, data, "sessionFile", err);
		}
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, data, "sessionId", tau_session_id(state->runtime->session), err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, data, "userMessages", (uint64_t)stats.user_messages, err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, data, "assistantMessages", (uint64_t)stats.assistant_messages,
					  err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, data, "toolCalls", (uint64_t)stats.tool_calls, err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, data, "toolResults", (uint64_t)stats.tool_results, err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, data, "totalMessages", (uint64_t)stats.total_messages, err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, tokens, "input", stats.usage.input, err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, tokens, "output", stats.usage.output, err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, tokens, "cacheRead", stats.usage.cache_read, err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, tokens, "cacheWrite", stats.usage.cache_write, err);
	}
	if (rc == TAU_OK) {
		rc = add_uint(doc, tokens, "total", stats.usage.total_tokens, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, data, "tokens", tokens, err);
	}
	if (rc == TAU_OK) {
		rc = add_real(doc, data, "cost", stats.usage.cost_total, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int rpc_get_entries(rpc_state *state, const char *id, const char *since,
						   tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, "get_entries", true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	yyjson_mut_val *entries;
	size_t count = tau_session_entry_count(state->runtime->session);
	size_t start = 0;
	size_t i;
	int rc = TAU_OK;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	entries = yyjson_mut_arr(doc);
	if (data == NULL || entries == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building entries");
		return TAU_ERR_NOMEM;
	}
	if (since != NULL) {
		bool found = false;

		for (i = 0; i < count; i++) {
			tau_session_entry_view view;

			if (tau_session_entry_at(state->runtime->session, i, &view) == TAU_OK &&
				view.id != NULL && strcmp(view.id, since) == 0) {
				start = i + 1;
				found = true;
				break;
			}
		}
		if (!found) {
			yyjson_mut_doc_free(doc);
			tau_err_set(err, TAU_ERR_INVALID, "rpc", "Entry not found: %s", since);
			return send_error(id, "get_entries", error_text(err, "entry not found"), err);
		}
	}
	for (i = start; rc == TAU_OK && i < count; i++) {
		tau_str entry_json;
		yyjson_mut_val *raw;

		tau_str_init(&entry_json);
		rc = tau_session_entry_json(state->runtime->session, i, &entry_json, err);
		if (rc == TAU_OK) {
			raw = yyjson_mut_rawncpy(doc, entry_json.data, entry_json.len);
			if (raw == NULL || !yyjson_mut_arr_append(entries, raw)) {
				tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building entries");
				rc = TAU_ERR_NOMEM;
			}
		}
		tau_str_free(&entry_json);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, data, "entries", entries, err);
	}
	if (rc == TAU_OK) {
		const char *leaf = tau_session_leaf_id(state->runtime->session);

		if (leaf != NULL) {
			rc = add_str(doc, data, "leafId", leaf, err);
		} else {
			rc = add_null(doc, data, "leafId", err);
		}
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int rpc_get_tree(rpc_state *state, const char *id, tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, "get_tree", true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	yyjson_mut_val *tree;
	yyjson_mut_val **nodes = NULL;
	yyjson_mut_val **children = NULL;
	size_t count = tau_session_entry_count(state->runtime->session);
	size_t i;
	int rc = TAU_OK;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	tree = yyjson_mut_arr(doc);
	if (data == NULL || tree == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building tree");
		return TAU_ERR_NOMEM;
	}
	if (count != 0) {
		nodes = (yyjson_mut_val **)calloc(count, sizeof(*nodes));
		children = (yyjson_mut_val **)calloc(count, sizeof(*children));
		if (nodes == NULL || children == NULL) {
			free(nodes);
			free(children);
			yyjson_mut_doc_free(doc);
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building tree");
			return TAU_ERR_NOMEM;
		}
	}
	for (i = 0; rc == TAU_OK && i < count; i++) {
		tau_str entry_json;
		yyjson_mut_val *node;
		yyjson_mut_val *child_array;
		yyjson_mut_val *raw;

		tau_str_init(&entry_json);
		rc = tau_session_entry_json(state->runtime->session, i, &entry_json, err);
		if (rc != TAU_OK) {
			tau_str_free(&entry_json);
			break;
		}
		node = yyjson_mut_obj(doc);
		child_array = yyjson_mut_arr(doc);
		raw = yyjson_mut_rawncpy(doc, entry_json.data, entry_json.len);
		tau_str_free(&entry_json);
		if (node == NULL || child_array == NULL || raw == NULL ||
			!yyjson_mut_obj_add_val(doc, node, "entry", raw) ||
			!yyjson_mut_obj_add_val(doc, node, "children", child_array)) {
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building tree");
			rc = TAU_ERR_NOMEM;
			break;
		}
		nodes[i] = node;
		children[i] = child_array;
	}
	for (i = 0; rc == TAU_OK && i < count; i++) {
		tau_session_entry_view view;
		yyjson_mut_val *parent = NULL;
		size_t j;

		rc = tau_session_entry_at(state->runtime->session, i, &view);
		if (rc != TAU_OK) {
			break;
		}
		if (view.parent_id != NULL && strcmp(view.parent_id, view.id) != 0) {
			for (j = 0; j < count; j++) {
				tau_session_entry_view candidate;

				if (tau_session_entry_at(state->runtime->session, j, &candidate) == TAU_OK &&
					candidate.id != NULL && strcmp(candidate.id, view.parent_id) == 0) {
					parent = children[j];
					break;
				}
			}
		}
		if (parent != NULL) {
			if (!yyjson_mut_arr_append(parent, nodes[i])) {
				tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building tree");
				rc = TAU_ERR_NOMEM;
			}
		} else if (!yyjson_mut_arr_append(tree, nodes[i])) {
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building tree");
			rc = TAU_ERR_NOMEM;
		}
	}
	free(nodes);
	free(children);
	if (rc == TAU_OK) {
		rc = add_val(doc, data, "tree", tree, err);
	}
	if (rc == TAU_OK) {
		const char *leaf = tau_session_leaf_id(state->runtime->session);

		if (leaf != NULL) {
			rc = add_str(doc, data, "leafId", leaf, err);
		} else {
			rc = add_null(doc, data, "leafId", err);
		}
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static yyjson_mut_val *source_info_value(yyjson_mut_doc *doc, const char *path,
										 tau_err *err) {
	yyjson_mut_val *obj = yyjson_mut_obj(doc);
	int rc;

	if (obj == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building source info");
		return NULL;
	}
	rc = add_str(doc, obj, "path", path, err);
	if (rc == TAU_OK) {
		rc = add_str(doc, obj, "source", path, err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, obj, "scope", "project", err);
	}
	if (rc == TAU_OK) {
		rc = add_str(doc, obj, "origin", "top-level", err);
	}
	if (rc != TAU_OK) {
		return NULL;
	}
	return obj;
}

static int rpc_get_commands(rpc_state *state, const char *id, tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, "get_commands", true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	yyjson_mut_val *commands;
	size_t i;
	int rc;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	if (state->runtime->prompt_templates == NULL || state->runtime->skills == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_INVALID, "rpc", "missing command resources");
		return send_error(id, "get_commands", error_text(err, "missing command resources"),
						  err);
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	commands = yyjson_mut_arr(doc);
	if (data == NULL || commands == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building commands");
		return TAU_ERR_NOMEM;
	}
	rc = TAU_OK;
	if (state->runtime->extension_host != NULL) {
		size_t command_count = tau_extension_host_command_count(
			state->runtime->extension_host);

		for (i = 0; rc == TAU_OK && i < command_count; i++) {
			const tau_extension_command *command = tau_extension_host_command_at(
				state->runtime->extension_host, i);
			yyjson_mut_val *item;
			yyjson_mut_val *source_info;
			int item_rc;

			if (command == NULL) {
				continue;
			}
			item = yyjson_mut_obj(doc);
			if (item == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "rpc",
							"out of memory building commands");
				rc = TAU_ERR_NOMEM;
				break;
			}
			item_rc = add_str(doc, item, "name", command->name, err);
			if (item_rc == TAU_OK) {
				item_rc = add_str(doc, item, "description", command->description, err);
			}
			if (item_rc == TAU_OK) {
				item_rc = add_str(doc, item, "source", "extension", err);
			}
			if (item_rc == TAU_OK) {
				source_info = source_info_value(doc, "extension", err);
				if (source_info == NULL) {
					item_rc = err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
				} else {
					item_rc = add_val(doc, item, "sourceInfo", source_info, err);
				}
			}
			if (item_rc == TAU_OK) {
				if (!yyjson_mut_arr_append(commands, item)) {
					tau_err_set(err, TAU_ERR_NOMEM, "rpc",
								"out of memory building commands");
					item_rc = TAU_ERR_NOMEM;
				}
			}
			if (item_rc != TAU_OK) {
				rc = item_rc;
			}
		}
	}
	for (i = 0; rc == TAU_OK && i < state->runtime->prompt_templates->len; i++) {
		const tau_prompt_template *template = &state->runtime->prompt_templates->items[i];
		yyjson_mut_val *item = yyjson_mut_obj(doc);
		yyjson_mut_val *source_info;
		int item_rc;

		if (item == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building commands");
			rc = TAU_ERR_NOMEM;
			break;
		}
		item_rc = add_str(doc, item, "name", template->name, err);
		if (item_rc == TAU_OK) {
			item_rc = add_str(doc, item, "description", template->description, err);
		}
		if (item_rc == TAU_OK) {
			item_rc = add_str(doc, item, "source", "prompt", err);
		}
		if (item_rc == TAU_OK) {
			source_info = source_info_value(doc, template->file_path, err);
			if (source_info == NULL) {
				item_rc = err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
			} else {
				item_rc = add_val(doc, item, "sourceInfo", source_info, err);
			}
		}
		if (item_rc == TAU_OK) {
			if (!yyjson_mut_arr_append(commands, item)) {
				tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building commands");
				item_rc = TAU_ERR_NOMEM;
			}
		}
		if (item_rc != TAU_OK) {
			rc = item_rc;
		}
	}
	for (i = 0; rc == TAU_OK && i < state->runtime->skills->len; i++) {
		const tau_skill *skill = &state->runtime->skills->items[i];
		yyjson_mut_val *item = yyjson_mut_obj(doc);
		char name[256];
		int item_rc;
		int written;

		if (item == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building commands");
			rc = TAU_ERR_NOMEM;
			break;
		}
		written = snprintf(name, sizeof(name), "skill:%s",
						   skill->name != NULL ? skill->name : "");
		if (written < 0 || written >= (int)sizeof(name)) {
			tau_err_set(err, TAU_ERR_INVALID, "rpc", "skill name is too long");
			rc = TAU_ERR_INVALID;
			break;
		}
		item_rc = add_str(doc, item, "name", name, err);
		if (item_rc == TAU_OK) {
			item_rc = add_str(doc, item, "description", skill->description, err);
		}
		if (item_rc == TAU_OK) {
			item_rc = add_str(doc, item, "source", "skill", err);
		}
		if (item_rc == TAU_OK) {
			yyjson_mut_val *source_info =
				source_info_value(doc, skill->file_path, err);

			if (source_info == NULL) {
				item_rc = err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
			} else {
				item_rc = add_val(doc, item, "sourceInfo", source_info, err);
			}
		}
		if (item_rc == TAU_OK) {
			if (!yyjson_mut_arr_append(commands, item)) {
				tau_err_set(err, TAU_ERR_NOMEM, "rpc",
							"out of memory building commands");
				item_rc = TAU_ERR_NOMEM;
			}
		}
		if (item_rc != TAU_OK) {
			rc = item_rc;
		}
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, data, "commands", commands, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int rpc_get_available_models(rpc_state *state, const char *id, const char *query,
									tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, "get_available_models", true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	yyjson_mut_val *models;
	size_t i;
	size_t model_count;
	int rc;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	models = yyjson_mut_arr(doc);
	if (data == NULL || models == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building models");
		return TAU_ERR_NOMEM;
	}
	rc = TAU_OK;
	model_count = available_model_count(state);
	for (i = 0; rc == TAU_OK && i < model_count; i++) {
		tau_ai_model_spec spec;
		const tau_ai_model *info = NULL;
		yyjson_mut_val *model;

		if (!available_model_at(state, i, &spec, &info)) {
			tau_err_set(err, TAU_ERR_STATE, "rpc", "model list changed unexpectedly");
			rc = TAU_ERR_STATE;
			break;
		}
		if (query != NULL && query[0] != '\0') {
			int score;

			if (info != NULL) {
				score = tau_ai_model_match_score(query, info);
			} else {
				char combined[192];

				(void)snprintf(combined, sizeof(combined), "%s/%s", spec.provider, spec.id);
				score = tau_ai_model_match_text(query, combined);
			}
			if (score == 0) {
				continue;
			}
		}
		model = model_value(doc, &spec, info, err);
		if (model == NULL || !yyjson_mut_arr_append(models, model)) {
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building models");
			rc = TAU_ERR_NOMEM;
		}
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, data, "models", models, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int rpc_get_available_thinking_levels(rpc_state *state, const char *id,
											 tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, "get_available_thinking_levels", true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	yyjson_mut_val *levels;
	size_t i;
	int rc = TAU_OK;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	levels = yyjson_mut_arr(doc);
	if (data == NULL || levels == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building levels");
		return TAU_ERR_NOMEM;
	}
	for (i = 0; rc == TAU_OK && i < tau_ai_thinking_level_count(); i++) {
		const char *level = tau_ai_thinking_level_at(i);

		if (strcmp(level, "off") != 0 && !model_reasoning(state)) {
			continue;
		}
		if (!yyjson_mut_arr_add_strcpy(doc, levels, level)) {
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building levels");
			rc = TAU_ERR_NOMEM;
		}
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, data, "levels", levels, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int apply_thinking_level(rpc_state *state, const char *level, tau_err *err) {
	const char *previous = effective_thinking(state);
	int rc;

	if (strcmp(previous, level) == 0) {
		return TAU_OK;
	}
	if (strcmp(level, "off") == 0) {
		state->runtime->spec.has_thinking = false;
		state->runtime->spec.thinking[0] = '\0';
	} else {
		(void)snprintf(state->runtime->spec.thinking, sizeof(state->runtime->spec.thinking), "%s", level);
		state->runtime->spec.has_thinking = true;
	}
	rc = tau_session_append_thinking_level_change(state->runtime->session, level, NULL, err);
	if (rc == TAU_OK) {
		rc = tau_session_flush(state->runtime->session, err);
	}
	if (rc == TAU_OK) {
		rc = send_thinking_changed(level, err);
	}
	return rc;
}

static int rpc_set_thinking_level(rpc_state *state, const char *id, const char *level,
								  tau_err *err) {
	char effective[16];
	int rc;

	if (level == NULL || !tau_ai_thinking_level_valid(level)) {
		return send_error(id, "set_thinking_level", "Invalid thinking level", err);
	}
	(void)snprintf(effective, sizeof(effective), "%s",
				   thinking_available(state, level) ? level : "off");
	rc = apply_thinking_level(state, effective, err);
	if (rc != TAU_OK) {
		return send_error(id, "set_thinking_level", error_text(err, "failed to set level"),
						  err);
	}
	return send_ok(id, "set_thinking_level", err);
}

static int rpc_cycle_thinking_level(rpc_state *state, const char *id, tau_err *err) {
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	const char *current = effective_thinking(state);
	size_t current_index = 0;
	size_t count = 0;
	size_t i;
	const char *next;
	int rc;

	if (!model_reasoning(state)) {
		return send_null_data(id, "cycle_thinking_level", err);
	}
	for (i = 0; i < tau_ai_thinking_level_count(); i++) {
		const char *level = tau_ai_thinking_level_at(i);

		if (strcmp(level, current) == 0) {
			current_index = count;
		}
		count++;
	}
	if (count == 0) {
		return send_null_data(id, "cycle_thinking_level", err);
	}
	next = tau_ai_thinking_level_at((current_index + 1) % count);
	if (next == NULL) {
		return send_error(id, "cycle_thinking_level", "No thinking levels available", err);
	}
	rc = apply_thinking_level(state, next, err);
	if (rc != TAU_OK) {
		return send_error(id, "cycle_thinking_level", error_text(err, "failed to cycle level"),
						  err);
	}
	doc = response_new(id, "cycle_thinking_level", true, err);
	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	if (data == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building response");
		return TAU_ERR_NOMEM;
	}
	rc = add_str(doc, data, "level", next, err);
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static const char *thinking_for_model(rpc_state *state, const tau_ai_model *info) {
	const tau_ai_model_spec *current = &state->runtime->spec;

	if (info == NULL || !info->reasoning) {
		return "off";
	}
	if (state->runtime->settings->default_thinking_level != NULL &&
		tau_ai_thinking_level_valid(state->runtime->settings->default_thinking_level)) {
		return state->runtime->settings->default_thinking_level;
	}
	if (current->has_thinking && tau_ai_thinking_level_valid(current->thinking)) {
		return current->thinking;
	}
	return "off";
}

static int apply_model(rpc_state *state, const tau_ai_model_spec *next,
					   const tau_ai_model *info, tau_err *err) {
	tau_rpc_runtime *runtime = state->runtime;
	tau_ai_model_spec spec = *next;
	const tau_ai_provider *provider;
	const char *base_url = NULL;
	const char *api_key = NULL;
	const char *api;
	const char *level;
	bool use_faux;
	bool old_has_thinking;
	char old_thinking[16];
	int rc;

	if (strcmp(spec.provider, "faux") == 0) {
		api = "faux";
		use_faux = true;
	} else if (info != NULL) {
		api = info->api;
		use_faux = false;
	} else if (strcmp(spec.provider, "anthropic") == 0) {
		api = "anthropic-messages";
		use_faux = false;
	} else if (strcmp(spec.provider, "openai") == 0) {
		api = "openai-completions";
		use_faux = false;
	} else {
		tau_err_set(err, TAU_ERR_INVALID, "rpc", "unknown provider '%s'", spec.provider);
		return TAU_ERR_INVALID;
	}

	if (use_faux) {
		if (runtime->faux == NULL || runtime->faux_ready == NULL) {
			tau_err_set(err, TAU_ERR_INVALID, "rpc", "missing faux provider state");
			return TAU_ERR_INVALID;
		}
		if (!*runtime->faux_ready) {
			const char *text = runtime->faux_text != NULL ? runtime->faux_text
														 : "faux response";

			tau_ai_faux_init(runtime->faux);
			*runtime->faux_ready = true;
			rc = tau_ai_faux_set_text(runtime->faux, text, strlen(text), err);
			if (rc != TAU_OK) {
				return rc;
			}
		}
		runtime->faux_provider = tau_ai_provider_faux(runtime->faux);
		provider = &runtime->faux_provider;
	} else {
		if (runtime->auth == NULL) {
			tau_err_set(err, TAU_ERR_INVALID, "rpc", "missing auth state");
			return TAU_ERR_INVALID;
		}
		{
			const char *explicit_key = runtime->no_auth ? "" : runtime->api_key_opt;

			if (explicit_key == NULL && info != NULL && info->api_key != NULL) {
				explicit_key = info->api_key;
			}
			if (explicit_key != NULL && explicit_key[0] == '\0') {
				api_key = "";
			} else {
				rc = tau_ai_auth_resolve_default(runtime->auth, spec.provider,
												 explicit_key, err);
				if (rc != TAU_OK) {
					return rc;
				}
				api_key = runtime->auth->api_key;
			}
		}
		provider = tau_ai_provider_find(api);
		if (provider == NULL) {
			tau_err_set(err, TAU_ERR_UNSUPPORTED, "rpc",
						"provider API '%s' is not implemented", api);
			return TAU_ERR_UNSUPPORTED;
		}
		base_url = runtime->base_url_override != NULL
					   ? runtime->base_url_override
					   : (info != NULL ? info->base_url : NULL);
	}

	level = thinking_for_model(state, info);
	spec.has_thinking = strcmp(level, "off") != 0;
	if (spec.has_thinking) {
		(void)snprintf(spec.thinking, sizeof(spec.thinking), "%s", level);
	} else {
		spec.thinking[0] = '\0';
	}

	old_has_thinking = runtime->spec.has_thinking;
	(void)snprintf(old_thinking, sizeof(old_thinking), "%s", runtime->spec.thinking);
	runtime->spec = spec;
	runtime->spec.has_thinking = old_has_thinking;
	(void)snprintf(runtime->spec.thinking, sizeof(runtime->spec.thinking), "%s",
				   old_thinking);
	runtime->max_tokens = runtime->max_tokens_override != 0
							  ? runtime->max_tokens_override
							  : (info != NULL && info->api_key != NULL ? info->max_tokens : 0);
	runtime->model_info = info;
	runtime->provider = provider;
	runtime->base_url = base_url;
	runtime->api_key = api_key;
	runtime->use_faux = use_faux;

	rc = tau_session_append_model_change(runtime->session, spec.provider, spec.id, NULL, err);
	if (rc == TAU_OK) {
		rc = tau_session_flush(runtime->session, err);
	}
	if (rc != TAU_OK) {
		return rc;
	}
	return apply_thinking_level(state, level, err);
}

static int send_model_data(const char *id, const char *command, rpc_state *state,
						   tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, command, true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *model;
	int rc;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	model = model_value(doc, &state->runtime->spec, state->runtime->model_info, err);
	if (model == NULL) {
		yyjson_mut_doc_free(doc);
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	rc = add_val(doc, root, "data", model, err);
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int rpc_set_model(rpc_state *state, const char *id, const char *provider,
						 const char *model_id, tau_err *err) {
	tau_ai_model_spec spec;
	const tau_ai_model *info = NULL;
	size_t count;
	size_t i;
	bool found = false;
	int rc;

	if (provider == NULL || model_id == NULL) {
		return send_error(id, "set_model", "Missing provider or modelId", err);
	}
	count = available_model_count(state);
	for (i = 0; i < count; i++) {
		if (!available_model_at(state, i, &spec, &info)) {
			break;
		}
		if (spec_matches(&spec, provider, model_id)) {
			found = true;
			break;
		}
	}
	if (!found) {
		char message[256];

		if (tau_ai_catalog_find(provider, model_id) != NULL &&
			!model_has_auth(state, provider, tau_ai_catalog_find(provider, model_id))) {
			(void)snprintf(message, sizeof(message), "No API key for %s/%s", provider,
						   model_id);
		} else {
			(void)snprintf(message, sizeof(message), "Model not found: %s/%s", provider,
						   model_id);
		}
		return send_error(id, "set_model", message, err);
	}
	rc = apply_model(state, &spec, info, err);
	if (rc != TAU_OK) {
		return send_error(id, "set_model", error_text(err, "failed to switch model"), err);
	}
	return send_model_data(id, "set_model", state, err);
}

static int rpc_cycle_model(rpc_state *state, const char *id, tau_err *err) {
	tau_ai_model_spec spec;
	const tau_ai_model *info = NULL;
	size_t count = available_model_count(state);
	size_t current_index = 0;
	size_t next_index;
	size_t i;
	bool found = false;
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	yyjson_mut_val *model;
	int rc;

	if (count <= 1) {
		return send_null_data(id, "cycle_model", err);
	}
	for (i = 0; i < count; i++) {
		tau_ai_model_spec candidate;
		const tau_ai_model *candidate_info = NULL;

		if (!available_model_at(state, i, &candidate, &candidate_info)) {
			break;
		}
		if (spec_matches(&candidate, state->runtime->spec.provider,
						 state->runtime->spec.id)) {
			current_index = i;
			found = true;
			break;
		}
	}
	if (!found) {
		current_index = 0;
	}
	next_index = (current_index + 1) % count;
	if (!available_model_at(state, next_index, &spec, &info)) {
		return send_error(id, "cycle_model", "No model available", err);
	}
	rc = apply_model(state, &spec, info, err);
	if (rc != TAU_OK) {
		return send_error(id, "cycle_model", error_text(err, "failed to cycle model"), err);
	}
	doc = response_new(id, "cycle_model", true, err);
	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	model = model_value(doc, &state->runtime->spec, state->runtime->model_info, err);
	if (data == NULL || model == NULL) {
		yyjson_mut_doc_free(doc);
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	rc = add_val(doc, data, "model", model, err);
	if (rc == TAU_OK) {
		rc = add_str(doc, data, "thinkingLevel", effective_thinking(state), err);
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, data, "isScoped", false, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static void replace_session(rpc_state *state, tau_session *new_session) {
	tau_rpc_runtime *runtime = state->runtime;
	tau_session *old = runtime->session;

	if (runtime->session_slot != NULL) {
		*runtime->session_slot = new_session;
	}
	runtime->session = new_session;
	if (old != NULL && old != new_session) {
		tau_session_free(old);
	}
}

static int update_session_dir(rpc_state *state, const tau_session *session, tau_err *err) {
	const char *path = tau_session_path(session);

	if (path == NULL || state->runtime->session_dir == NULL) {
		return TAU_OK;
	}
	return tau_path_dirname(path, state->runtime->session_dir, err);
}

static int create_rpc_session(rpc_state *state, const char *parent, tau_session **out,
							  tau_err *err) {
	tau_rpc_runtime *runtime = state->runtime;
	tau_session *session = NULL;
	bool persisted = tau_session_path(runtime->session) != NULL;
	int rc;

	*out = NULL;
	if (!persisted) {
		rc = tau_session_new(runtime->cwd, NULL, &session, err);
	} else {
		char id[37];
		tau_str path;

		tau_str_init(&path);
		if (runtime->session_dir == NULL || runtime->session_dir->data == NULL ||
			runtime->session_dir->data[0] == '\0') {
			tau_err_set(err, TAU_ERR_STATE, "rpc", "missing session directory");
			return TAU_ERR_STATE;
		}
		rc = tau_uuid_v4_string(id, err);
		if (rc == TAU_OK) {
			rc = tau_session_default_path(runtime->session_dir->data, id, &path, err);
		}
		if (rc == TAU_OK) {
			rc = tau_session_new_with_id(runtime->cwd, path.data, id, &session, err);
		}
		tau_str_free(&path);
	}
	if (rc == TAU_OK && parent != NULL && parent[0] != '\0') {
		rc = tau_session_set_parent_session(session, parent, err);
	}
	if (rc != TAU_OK) {
		tau_session_free(session);
		return rc;
	}
	*out = session;
	return TAU_OK;
}

static int create_branched_rpc_session(rpc_state *state, const tau_session *source,
									   const char *leaf_id, tau_session **out, tau_err *err) {
	tau_rpc_runtime *runtime = state->runtime;
	const char *source_path = tau_session_path(source);
	char id[37];
	tau_str path;
	int rc;

	*out = NULL;
	if (source_path == NULL) {
		return tau_session_create_branched(source, leaf_id, runtime->cwd, NULL, out, err);
	}
	if (!tau_fs_exists(source_path)) {
		tau_err_set(err, TAU_ERR_STATE, "rpc",
					"This session has not been saved yet. Send a message before cloning or "
					"forking it.");
		return TAU_ERR_STATE;
	}
	if (runtime->session_dir == NULL || runtime->session_dir->data == NULL ||
		runtime->session_dir->data[0] == '\0') {
		tau_err_set(err, TAU_ERR_STATE, "rpc", "missing session directory");
		return TAU_ERR_STATE;
	}
	tau_str_init(&path);
	rc = tau_uuid_v4_string(id, err);
	if (rc == TAU_OK) {
		rc = tau_session_default_path(runtime->session_dir->data, id, &path, err);
	}
	if (rc == TAU_OK) {
		rc = tau_session_create_branched(source, leaf_id, runtime->cwd, path.data, out, err);
	}
	tau_str_free(&path);
	return rc;
}

static int send_cancelled_data(const char *id, const char *command, tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, command, true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	int rc;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	if (data == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building response");
		return TAU_ERR_NOMEM;
	}
	rc = add_bool(doc, data, "cancelled", false, err);
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int rpc_new_session(rpc_state *state, const char *id, const char *parent,
						   tau_err *err) {
	tau_session *new_session = NULL;
	int rc = create_rpc_session(state, parent, &new_session, err);

	if (rc != TAU_OK) {
		return send_error(id, "new_session", error_text(err, "failed to create session"), err);
	}
	rc = update_session_dir(state, new_session, err);
	if (rc != TAU_OK) {
		tau_session_free(new_session);
		return send_error(id, "new_session", error_text(err, "failed to update session dir"),
						  err);
	}
	replace_session(state, new_session);
	rpc_queue_clear(&state->steering);
	rpc_queue_clear(&state->follow_up);
	return send_cancelled_data(id, "new_session", err);
}

static int rpc_switch_session(rpc_state *state, const char *id, const char *session_path,
							  tau_err *err) {
	tau_session *new_session = NULL;
	const char *new_cwd;
	int rc;

	if (state->runtime->no_session) {
		return send_error(id, "switch_session",
						  "Session switching is disabled by --no-session", err);
	}
	if (session_path == NULL || session_path[0] == '\0') {
		return send_error(id, "switch_session", "Missing sessionPath", err);
	}
	rc = tau_session_open(session_path, &new_session, err);
	if (rc != TAU_OK) {
		return send_error(id, "switch_session", error_text(err, "failed to open session"),
						  err);
	}
	new_cwd = tau_session_cwd(new_session);
	if (new_cwd != NULL && new_cwd[0] != '\0' && state->runtime->cwd != NULL &&
		strcmp(new_cwd, state->runtime->cwd) != 0) {
		tau_session_free(new_session);
		return send_error(id, "switch_session",
						  "Cannot switch to a session with a different working directory", err);
	}
	rc = update_session_dir(state, new_session, err);
	if (rc != TAU_OK) {
		tau_session_free(new_session);
		return send_error(id, "switch_session", error_text(err, "failed to update session dir"),
						  err);
	}
	replace_session(state, new_session);
	rpc_queue_clear(&state->steering);
	rpc_queue_clear(&state->follow_up);
	return send_cancelled_data(id, "switch_session", err);
}

static int rpc_get_fork_messages(rpc_state *state, const char *id, tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, "get_fork_messages", true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	yyjson_mut_val *messages;
	size_t count = tau_session_entry_count(state->runtime->session);
	size_t i;
	int rc;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	messages = yyjson_mut_arr(doc);
	if (data == NULL || messages == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building fork messages");
		return TAU_ERR_NOMEM;
	}
	rc = TAU_OK;
	for (i = 0; rc == TAU_OK && i < count; i++) {
		tau_session_entry_view view;
		tau_str text;
		yyjson_mut_val *item;

		if (tau_session_entry_at(state->runtime->session, i, &view) != TAU_OK) {
			continue;
		}
		if (view.type == NULL || strcmp(view.type, "message") != 0 || view.message == NULL ||
			view.message->role != TAU_AI_ROLE_USER) {
			continue;
		}
		tau_str_init(&text);
		rc = message_text(view.message, &text, err);
		if (rc == TAU_OK && text.len != 0) {
			item = yyjson_mut_obj(doc);
			if (item == NULL) {
				tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building fork message");
				rc = TAU_ERR_NOMEM;
			} else {
				rc = add_str(doc, item, "entryId", view.id, err);
				if (rc == TAU_OK) {
					rc = add_str(doc, item, "text", tau_str_cstr(&text), err);
				}
				if (rc == TAU_OK && !yyjson_mut_arr_append(messages, item)) {
					tau_err_set(err, TAU_ERR_NOMEM, "rpc",
								"out of memory building fork messages");
					rc = TAU_ERR_NOMEM;
				}
			}
		}
		tau_str_free(&text);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, data, "messages", messages, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int rpc_fork_or_clone(rpc_state *state, const char *id, const char *entry_id,
							 bool clone, tau_err *err) {
	tau_session *source = state->runtime->session;
	tau_session *new_session = NULL;
	const char *target_leaf = NULL;
	tau_str selected;
	bool found = false;
	size_t i;
	int rc;

	tau_str_init(&selected);
	if (clone) {
		target_leaf = tau_session_leaf_id(source);
		if (target_leaf == NULL) {
			return send_error(id, "clone", "Cannot clone session: no current entry selected",
							  err);
		}
	} else {
		tau_session_entry_view view;

		if (entry_id == NULL || entry_id[0] == '\0') {
			return send_error(id, "fork", "Invalid entry ID for forking", err);
		}
		for (i = 0; i < tau_session_entry_count(source); i++) {
			if (tau_session_entry_at(source, i, &view) == TAU_OK && view.id != NULL &&
				strcmp(view.id, entry_id) == 0) {
				found = true;
				break;
			}
		}
		if (!found) {
			return send_error(id, "fork", "Invalid entry ID for forking", err);
		}
		if (view.type == NULL || strcmp(view.type, "message") != 0 ||
			view.message == NULL || view.message->role != TAU_AI_ROLE_USER) {
			return send_error(id, "fork", "Invalid entry ID for forking", err);
		}
		target_leaf = view.parent_id;
		rc = message_text(view.message, &selected, err);
		if (rc != TAU_OK) {
			tau_str_free(&selected);
			return send_error(id, "fork", error_text(err, "failed to read message"), err);
		}
	}

	if (target_leaf == NULL) {
		const char *parent = tau_session_path(source);

		rc = create_rpc_session(state, parent, &new_session, err);
	} else {
		rc = create_branched_rpc_session(state, source, target_leaf, &new_session, err);
	}
	if (rc != TAU_OK) {
		tau_str_free(&selected);
		return send_error(id, clone ? "clone" : "fork",
						  error_text(err, "failed to fork session"), err);
	}
	rc = update_session_dir(state, new_session, err);
	if (rc != TAU_OK) {
		tau_session_free(new_session);
		tau_str_free(&selected);
		return send_error(id, clone ? "clone" : "fork",
						  error_text(err, "failed to update session dir"), err);
	}
	replace_session(state, new_session);
	rpc_queue_clear(&state->steering);
	rpc_queue_clear(&state->follow_up);
	if (clone) {
		tau_str_free(&selected);
		return send_cancelled_data(id, "clone", err);
	}
	{
		yyjson_mut_doc *doc = response_new(id, "fork", true, err);
		yyjson_mut_val *root;
		yyjson_mut_val *data;
		int send_rc;

		if (doc == NULL) {
			tau_str_free(&selected);
			return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
		}
		root = yyjson_mut_doc_get_root(doc);
		data = yyjson_mut_obj(doc);
		if (data == NULL) {
			yyjson_mut_doc_free(doc);
			tau_str_free(&selected);
			tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building response");
			return TAU_ERR_NOMEM;
		}
		send_rc = add_str(doc, data, "text", tau_str_cstr(&selected), err);
		if (send_rc == TAU_OK) {
			send_rc = add_bool(doc, data, "cancelled", false, err);
		}
		if (send_rc == TAU_OK) {
			send_rc = add_val(doc, root, "data", data, err);
		}
		if (send_rc == TAU_OK) {
			send_rc = send_doc(doc, err);
		}
		yyjson_mut_doc_free(doc);
		tau_str_free(&selected);
		return send_rc;
	}
}

static int rpc_set_session_name(rpc_state *state, const char *id, const char *name,
								tau_err *err) {
	const char *cursor;
	int rc;

	if (name == NULL) {
		return send_error(id, "set_session_name", "Missing name", err);
	}
	cursor = name;
	while (isspace((unsigned char)*cursor)) {
		cursor++;
	}
	if (*cursor == '\0') {
		return send_error(id, "set_session_name", "Session name cannot be empty", err);
	}
	rc = tau_session_append_session_info(state->runtime->session, name, NULL, err);
	if (rc != TAU_OK) {
		return send_error(id, "set_session_name",
						  error_text(err, "failed to set session name"), err);
	}
	rc = send_session_info_changed(tau_session_name(state->runtime->session), err);
	if (rc != TAU_OK) {
		return rc;
	}
	return send_ok(id, "set_session_name", err);
}

typedef struct {
	const char *id;
	tau_err *err;
} rpc_bash_stream;

static int rpc_bash_on_output(const char *text, size_t len, void *ctx) {
	rpc_bash_stream *stream = (rpc_bash_stream *)ctx;

	return send_bash_execution_update(stream->id, text, len, stream->err);
}

static bool rpc_bash_should_abort(void *ctx) {
	return rpc_input_bash_abort_requested((rpc_input *)ctx);
}

static int rpc_bash(rpc_state *state, const char *id, const char *command,
					bool exclude_from_context, tau_err *err) {
	tau_bash_result result;
	tau_bash_options options;
	tau_bash_execution bash_entry;
	rpc_bash_stream stream;
	tau_err run_err;
	tau_err record_err;
	const char *cwd;
	char *entry_id = NULL;
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	int rc;

	if (command == NULL) {
		return send_error(id, "bash", "Missing command", err);
	}
	cwd = tau_session_cwd(state->runtime->session);
	if (cwd == NULL || cwd[0] == '\0') {
		cwd = state->runtime->cwd;
	}
	tau_bash_result_init(&result);
	tau_err_clear(&run_err);
	tau_err_clear(&record_err);
	memset(&options, 0, sizeof(options));
	stream.id = id;
	stream.err = &run_err;
	options.on_output = rpc_bash_on_output;
	options.on_output_ctx = &stream;
	options.should_abort = rpc_bash_should_abort;
	options.should_abort_ctx = state->input;
	rpc_input_clear_bash_abort(state->input);
	rc = tau_bash_execute_ex(command, cwd, &options, &result, &run_err);
	if (rc != TAU_OK) {
		const char *message = error_text(&run_err, "failed to run command");

		tau_bash_result_free(&result);
		if (rc == TAU_ERR_IO) {
			return rc;
		}
		return send_error(id, "bash", message, err);
	}
	memset(&bash_entry, 0, sizeof(bash_entry));
	bash_entry.command = command;
	bash_entry.output = result.output;
	bash_entry.exit_code = result.exit_code;
	bash_entry.has_exit_code = result.has_exit_code;
	bash_entry.cancelled = result.cancelled;
	bash_entry.truncated = result.truncated;
	bash_entry.full_output_path = result.full_output_path;
	bash_entry.timestamp_ms = (int64_t)tau_wall_ms();
	bash_entry.exclude_from_context = exclude_from_context;
	rc = tau_session_append_bash_execution(state->runtime->session, &bash_entry, &entry_id,
										   &record_err);
	free(entry_id);
	if (rc != TAU_OK) {
		const char *message = error_text(&record_err, "failed to record bash execution");

		tau_bash_result_free(&result);
		return send_error(id, "bash", message, err);
	}
	doc = response_new(id, "bash", true, err);
	if (doc == NULL) {
		tau_bash_result_free(&result);
		return err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	if (data == NULL) {
		yyjson_mut_doc_free(doc);
		tau_bash_result_free(&result);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building response");
		return TAU_ERR_NOMEM;
	}
	rc = add_str(doc, data, "output", result.output != NULL ? result.output : "", err);
	if (rc == TAU_OK && result.has_exit_code) {
		rc = add_int(doc, data, "exitCode", result.exit_code, err);
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, data, "cancelled", result.cancelled, err);
	}
	if (rc == TAU_OK) {
		rc = add_bool(doc, data, "truncated", result.truncated, err);
	}
	if (rc == TAU_OK && result.full_output_path != NULL) {
		rc = add_str(doc, data, "fullOutputPath", result.full_output_path, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	tau_bash_result_free(&result);
	return rc;
}

static int rpc_export_html(rpc_state *state, const char *id, const char *output_path,
						   tau_err *err) {
	char *path = NULL;
	tau_err export_err;
	yyjson_mut_doc *doc;
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	int rc;

	tau_err_clear(&export_err);
	rc = tau_export_html(state->runtime->session, output_path, state->runtime->cwd, &path,
						 &export_err);
	if (rc != TAU_OK) {
		const char *message = error_text(&export_err, "failed to export session");

		free(path);
		return send_error(id, "export_html", message, err);
	}
	doc = response_new(id, "export_html", true, err);
	if (doc == NULL) {
		free(path);
		return err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	if (data == NULL) {
		yyjson_mut_doc_free(doc);
		free(path);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building response");
		return TAU_ERR_NOMEM;
	}
	rc = add_str(doc, data, "path", path, err);
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	free(path);
	return rc;
}

static int rpc_set_queue_mode(rpc_state *state, const char *id, const char *command,
							  const char *mode, bool steering, tau_err *err) {
	tau_agent_queue_mode parsed;

	if (mode == NULL) {
		return send_error(id, command, "Missing queue mode", err);
	}
	if (strcmp(mode, "all") == 0) {
		parsed = TAU_AGENT_QUEUE_ALL;
	} else if (strcmp(mode, "one-at-a-time") == 0) {
		parsed = TAU_AGENT_QUEUE_ONE_AT_A_TIME;
	} else {
		return send_error(id, command, "Invalid queue mode", err);
	}
	if (steering) {
		state->steering_mode = parsed;
	} else {
		state->follow_up_mode = parsed;
	}
	return send_ok(id, command, err);
}

static int rpc_queue_input(rpc_state *state, const tau_json *json, const char *id,
						   const char *command, const char *message, tau_vec *queue,
						   tau_err *err) {
	tau_ai_message queued;
	tau_str text;
	int rc;

	memset(&queued, 0, sizeof(queued));
	if ((message == NULL || message[0] == '\0') && !rpc_has_images(json)) {
		return send_error(id, command, "Message cannot be empty", err);
	}
	tau_str_init(&text);
	rc = expand_rpc_text(state->runtime, message != NULL ? message : "", &text, err);
	if (rc == TAU_OK) {
		rc = make_queued_message(&text, json, state->runtime->model_info, &queued, err);
	}
	tau_str_free(&text);
	if (rc == TAU_OK) {
		rc = rpc_queue_push(queue, &queued, err);
	}
	if (rc != TAU_OK) {
		tau_ai_message_free(&queued);
		return send_error(id, command, error_text(err, "failed to queue input"), err);
	}
	rc = send_queue_update(state, err);
	if (rc != TAU_OK) {
		return rc;
	}
	return send_disposition(id, command, "queued", err);
}

static int rpc_clear_queue(rpc_state *state, tau_agent *agent, const char *id, tau_err *err) {
	yyjson_mut_doc *doc = response_new(id, "clear_queue", true, err);
	yyjson_mut_val *root;
	yyjson_mut_val *data;
	yyjson_mut_val *steering = NULL;
	yyjson_mut_val *follow_up = NULL;
	int rc;

	if (doc == NULL) {
		return err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	root = yyjson_mut_doc_get_root(doc);
	data = yyjson_mut_obj(doc);
	if (data == NULL) {
		yyjson_mut_doc_free(doc);
		tau_err_set(err, TAU_ERR_NOMEM, "rpc", "out of memory building queue");
		return TAU_ERR_NOMEM;
	}
	rc = queue_to_array(doc, &state->steering, &steering, err);
	if (rc == TAU_OK) {
		rc = queue_to_array(doc, &state->follow_up, &follow_up, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, data, "steering", steering, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, data, "followUp", follow_up, err);
	}
	if (rc == TAU_OK) {
		rc = add_val(doc, root, "data", data, err);
	}
	if (rc == TAU_OK) {
		rpc_queue_clear(&state->steering);
		rpc_queue_clear(&state->follow_up);
		if (agent != NULL) {
			tau_agent_clear_queues(agent);
		}
		rc = send_queue_update(state, err);
	}
	if (rc == TAU_OK) {
		rc = send_doc(doc, err);
	}
	yyjson_mut_doc_free(doc);
	return rc;
}

static int rpc_queue_input_live(rpc_state *state, tau_agent *agent, const tau_json *json,
								const char *id, const char *command, const char *message,
								tau_vec *queue, bool steering, tau_err *err) {
	tau_ai_message queued;
	tau_str text;
	int rc;

	memset(&queued, 0, sizeof(queued));
	if ((message == NULL || message[0] == '\0') && !rpc_has_images(json)) {
		return send_error(id, command, "Message cannot be empty", err);
	}
	tau_str_init(&text);
	rc = expand_rpc_text(state->runtime, message != NULL ? message : "", &text, err);
	if (rc == TAU_OK) {
		rc = make_queued_message(&text, json, state->runtime->model_info, &queued, err);
	}
	tau_str_free(&text);
	if (rc == TAU_OK) {
		rc = rpc_queue_push(queue, &queued, err);
	}
	if (rc != TAU_OK) {
		tau_ai_message_free(&queued);
		return send_error(id, command, error_text(err, "failed to queue input"), err);
	}
	{
		const tau_ai_message *stored =
			(const tau_ai_message *)tau_vec_at(queue, queue->len - 1);

		rc = steering ? tau_agent_steer(agent, stored, err)
					  : tau_agent_follow_up(agent, stored, err);
	}
	if (rc != TAU_OK) {
		rpc_queue_remove_last(queue);
		return send_error(id, command, error_text(err, "failed to queue input"), err);
	}
	rc = send_queue_update(state, err);
	if (rc != TAU_OK) {
		return rc;
	}
	return send_disposition(id, command, "queued", err);
}

static int rpc_control_dispatch(rpc_state *state, tau_agent *agent, const tau_json *json,
								const char *id, const char *type, tau_err *err) {
	if (agent == NULL && strcmp(type, "abort") != 0 &&
		strcmp(type, "abort_retry") != 0 && strcmp(type, "abort_bash") != 0 &&
		strcmp(type, "clear_queue") != 0) {
		return send_error(id, type,
						  "Command is not valid while an extension command is waiting", err);
	}
	if (strcmp(type, "prompt") == 0) {
		const char *behavior = tau_json_get_str(json, "streamingBehavior");
		const char *message = tau_json_get_str(json, "message");

		if (behavior == NULL) {
			return send_error(
				id, type,
				"Agent is already processing. Specify streamingBehavior ('steer' or 'followUp') to queue the message.",
				err);
		}
		if (strcmp(behavior, "steer") == 0) {
			return rpc_queue_input_live(state, agent, json, id, type, message, &state->steering,
										true, err);
		}
		if (strcmp(behavior, "followUp") == 0) {
			return rpc_queue_input_live(state, agent, json, id, type, message, &state->follow_up,
										false, err);
		}
		return send_error(id, type,
						  "Invalid streamingBehavior; expected 'steer' or 'followUp'", err);
	}
	if (strcmp(type, "steer") == 0 || strcmp(type, "follow_up") == 0) {
		bool steering = strcmp(type, "steer") == 0;

		return rpc_queue_input_live(state, agent, json, id, type,
									tau_json_get_str(json, "message"),
									steering ? &state->steering : &state->follow_up, steering,
									err);
	}
	if (strcmp(type, "abort") == 0) {
		if (agent != NULL) {
			tau_agent_abort(agent);
		} else {
			state->ui_cancel = true;
		}
		return send_ok(id, type, err);
	}
	if (strcmp(type, "abort_retry") == 0 || strcmp(type, "abort_bash") == 0) {
		return send_ok(id, type, err);
	}
	if (strcmp(type, "clear_queue") == 0) {
		return rpc_clear_queue(state, agent, id, err);
	}
	return send_error(id, type, "Command is not valid while the agent is processing", err);
}

static bool rpc_is_control_type(const char *type) {
	return strcmp(type, "prompt") == 0 || strcmp(type, "steer") == 0 ||
		   strcmp(type, "follow_up") == 0 || strcmp(type, "abort") == 0 ||
		   strcmp(type, "abort_retry") == 0 || strcmp(type, "abort_bash") == 0 ||
		   strcmp(type, "clear_queue") == 0 || strcmp(type, "extension_ui_response") == 0;
}

static int rpc_defer_line(rpc_state *state, char *line, tau_err *err) {
	char **slot = (char **)tau_vec_push(&state->deferred, err);

	if (slot == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	*slot = line;
	return TAU_OK;
}

static int rpc_dispatch(rpc_state *state, const tau_json *json, const char *id,
						const char *type, tau_err *err) {
	if (strcmp(type, "prompt") == 0) {
		const char *message = tau_json_get_str(json, "message");

		return rpc_prompt(state, json, id, message, err);
	}
	if (strcmp(type, "steer") == 0 || strcmp(type, "follow_up") == 0) {
		if (strcmp(type, "steer") == 0) {
			return rpc_queue_input(state, json, id, type, tau_json_get_str(json, "message"),
								   &state->steering, err);
		}
		return rpc_queue_input(state, json, id, type, tau_json_get_str(json, "message"),
							   &state->follow_up, err);
	}
	if (strcmp(type, "abort") == 0) {
		return send_ok(id, type, err);
	}
	if (strcmp(type, "get_state") == 0) {
		return rpc_get_state(state, id, err);
	}
	if (strcmp(type, "get_messages") == 0) {
		return rpc_get_messages(state, id, err);
	}
	if (strcmp(type, "get_last_assistant_text") == 0) {
		return rpc_get_last_assistant_text(state, id, err);
	}
	if (strcmp(type, "get_session_stats") == 0) {
		return rpc_get_session_stats(state, id, err);
	}
	if (strcmp(type, "get_entries") == 0) {
		return rpc_get_entries(state, id, tau_json_get_str(json, "since"), err);
	}
	if (strcmp(type, "get_tree") == 0) {
		return rpc_get_tree(state, id, err);
	}
	if (strcmp(type, "get_commands") == 0) {
		return rpc_get_commands(state, id, err);
	}
	if (strcmp(type, "get_available_models") == 0) {
		return rpc_get_available_models(state, id, tau_json_get_str(json, "query"), err);
	}
	if (strcmp(type, "set_model") == 0) {
		return rpc_set_model(state, id, tau_json_get_str(json, "provider"),
							 tau_json_get_str(json, "modelId"), err);
	}
	if (strcmp(type, "cycle_model") == 0) {
		return rpc_cycle_model(state, id, err);
	}
	if (strcmp(type, "get_available_thinking_levels") == 0) {
		return rpc_get_available_thinking_levels(state, id, err);
	}
	if (strcmp(type, "set_thinking_level") == 0) {
		return rpc_set_thinking_level(state, id, tau_json_get_str(json, "level"), err);
	}
	if (strcmp(type, "cycle_thinking_level") == 0) {
		return rpc_cycle_thinking_level(state, id, err);
	}
	if (strcmp(type, "set_steering_mode") == 0) {
		return rpc_set_queue_mode(state, id, type, tau_json_get_str(json, "mode"), true, err);
	}
	if (strcmp(type, "set_follow_up_mode") == 0) {
		return rpc_set_queue_mode(state, id, type, tau_json_get_str(json, "mode"), false,
								  err);
	}
	if (strcmp(type, "compact") == 0) {
		return rpc_compact(state, id, tau_json_get_str(json, "customInstructions"), err);
	}
	if (strcmp(type, "set_auto_compaction") == 0) {
		bool enabled;

		if (!tau_json_get_bool(json, "enabled", &enabled)) {
			return send_error(id, type, "Missing enabled flag", err);
		}
		state->runtime->settings->compaction_enabled = enabled;
		return send_ok(id, type, err);
	}
	if (strcmp(type, "set_auto_retry") == 0) {
		bool enabled;

		if (!tau_json_get_bool(json, "enabled", &enabled)) {
			return send_error(id, type, "Missing enabled flag", err);
		}
		state->auto_retry = enabled;
		return send_ok(id, type, err);
	}
	if (strcmp(type, "abort_retry") == 0 || strcmp(type, "abort_bash") == 0) {
		return send_ok(id, type, err);
	}
	if (strcmp(type, "clear_queue") == 0) {
		return rpc_clear_queue(state, NULL, id, err);
	}
	if (strcmp(type, "new_session") == 0) {
		return rpc_new_session(state, id, tau_json_get_str(json, "parentSession"), err);
	}
	if (strcmp(type, "switch_session") == 0) {
		return rpc_switch_session(state, id, tau_json_get_str(json, "sessionPath"), err);
	}
	if (strcmp(type, "get_fork_messages") == 0) {
		return rpc_get_fork_messages(state, id, err);
	}
	if (strcmp(type, "fork") == 0) {
		return rpc_fork_or_clone(state, id, tau_json_get_str(json, "entryId"), false, err);
	}
	if (strcmp(type, "clone") == 0) {
		return rpc_fork_or_clone(state, id, NULL, true, err);
	}
	if (strcmp(type, "set_session_name") == 0) {
		return rpc_set_session_name(state, id, tau_json_get_str(json, "name"), err);
	}
	if (strcmp(type, "bash") == 0) {
		bool exclude_from_context = false;

		(void)tau_json_get_bool(json, "excludeFromContext", &exclude_from_context);
		return rpc_bash(state, id, tau_json_get_str(json, "command"), exclude_from_context,
						err);
	}
	if (strcmp(type, "export_html") == 0) {
		return rpc_export_html(state, id, tau_json_get_str(json, "outputPath"), err);
	}
	{
		char message[256];

		(void)snprintf(message, sizeof(message), "Unknown command: %s", type);
		return send_error(id, type, message, err);
	}
}

static int rpc_handle(rpc_state *state, const tau_json *json, const char *id,
					  const char *type, tau_err *err) {
	int rc = rpc_dispatch(state, json, id, type, err);

	if (rc != TAU_OK && rc != TAU_ERR_IO) {
		if (err->code == TAU_OK) {
			tau_err_set(err, rc, "rpc", "command failed");
		}
		return send_error(id, type, error_text(err, "command failed"), err);
	}
	return rc;
}

static int rpc_handle_line(rpc_state *state, const char *line, tau_err *err) {
	tau_json json;
	tau_err parse_err;
	const char *type;
	const char *id;
	int rc;

	tau_json_init(&json);
	tau_err_clear(&parse_err);
	if (tau_json_parse(&json, line, strlen(line), &parse_err) != TAU_OK) {
		tau_err_clear(err);
		rc = send_error(NULL, "parse", error_text(&parse_err, "invalid JSON command"), err);
		tau_json_free(&json);
		return rc;
	}
	if (!tau_json_is_object(&json)) {
		tau_err_clear(err);
		rc = send_error(NULL, "parse", "Command must be a JSON object", err);
		tau_json_free(&json);
		return rc;
	}
	type = tau_json_get_str(&json, "type");
	id = tau_json_get_str(&json, "id");
	tau_err_clear(err);
	if (type == NULL) {
		rc = send_error(id, "parse", "Missing command type", err);
	} else if (strcmp(type, "extension_ui_response") == 0) {
		rc = TAU_OK;
	} else {
		rc = rpc_handle(state, &json, id, type, err);
	}
	tau_json_free(&json);
	return rc;
}

static int rpc_handle_control_line(rpc_event_output *out, char *line, tau_err *err) {
	tau_json json;
	tau_err parse_err;
	const char *type;
	const char *id;
	bool deferred = false;
	int rc;

	tau_json_init(&json);
	tau_err_clear(&parse_err);
	if (tau_json_parse(&json, line, strlen(line), &parse_err) != TAU_OK) {
		tau_err_clear(err);
		rc = send_error(NULL, "parse", error_text(&parse_err, "invalid JSON command"), err);
		goto done;
	}
	if (!tau_json_is_object(&json)) {
		tau_err_clear(err);
		rc = send_error(NULL, "parse", "Command must be a JSON object", err);
		goto done;
	}
	type = tau_json_get_str(&json, "type");
	id = tau_json_get_str(&json, "id");
	if (type == NULL) {
		tau_err_clear(err);
		rc = send_error(id, "parse", "Missing command type", err);
		goto done;
	}
	if (strcmp(type, "extension_ui_response") == 0) {
		rc = TAU_OK;
		goto done;
	}
	tau_err_clear(err);
	if (rpc_is_control_type(type) &&
		(strcmp(type, "prompt") != 0 || tau_json_get_str(&json, "streamingBehavior") != NULL)) {
		rc = rpc_control_dispatch(out->state, out->agent, &json, id, type, err);
		if (rc != TAU_OK && rc != TAU_ERR_IO) {
			if (err->code == TAU_OK) {
				tau_err_set(err, rc, "rpc", "command failed");
			}
			rc = send_error(id, type, error_text(err, "command failed"), err);
		}
	} else {
		rc = rpc_defer_line(out->state, line, err);
		if (rc == TAU_OK) {
			deferred = true;
		}
	}
done:
	tau_json_free(&json);
	if (!deferred) {
		free(line);
	}
	return rc;
}

static void rpc_drain_controls(rpc_event_output *out) {
	if (out == NULL || out->failed || out->input == NULL || out->state == NULL ||
		out->agent == NULL) {
		return;
	}
	for (;;) {
		char *line = rpc_input_try_pop(out->input);
		tau_err err;
		int rc;

		if (line == NULL) {
			break;
		}
		tau_err_clear(&err);
		rc = rpc_handle_control_line(out, line, &err);
		if (rc != TAU_OK) {
			out->failed = true;
			if (err.code != TAU_OK) {
				out->error = err;
			} else if (out->error.code == TAU_OK) {
				tau_err_set(&out->error, TAU_ERR_IO, "rpc", "failed to handle control command");
			}
			break;
		}
	}
}

static char *rpc_next_line(rpc_state *state, rpc_input *input, bool *eof, tau_err *err) {
	char *line;

	if (state->deferred.len != 0) {
		char **items = (char **)state->deferred.data;

		line = items[0];
		state->deferred.len--;
		if (state->deferred.len != 0) {
			memmove(&items[0], &items[1], state->deferred.len * sizeof(*items));
		}
		items[state->deferred.len] = NULL;
		if (eof != NULL) {
			*eof = false;
		}
		tau_err_clear(err);
		return line;
	}
	return rpc_input_pop(input, eof, err);
}

static void rpc_deferred_free(rpc_state *state) {
	size_t i;

	for (i = 0; i < state->deferred.len; i++) {
		free(*(char **)tau_vec_at(&state->deferred, i));
	}
	tau_vec_free(&state->deferred);
}

int tau_rpc_loop(tau_rpc_runtime *runtime, tau_err *err) {
	rpc_state state;
	rpc_input input;
	tau_signal_guard signals;
	bool eof = false;
	bool ui_installed = false;
	int rc = TAU_OK;

	if (runtime == NULL || runtime->session == NULL || runtime->settings == NULL ||
		runtime->provider == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "rpc", "invalid RPC runtime");
		return TAU_ERR_INVALID;
	}
	memset(&state, 0, sizeof(state));
	state.runtime = runtime;
	state.steering_mode = TAU_AGENT_QUEUE_ONE_AT_A_TIME;
	state.follow_up_mode = TAU_AGENT_QUEUE_ONE_AT_A_TIME;
	state.auto_retry = true;
	rc = tau_stdout_writer_new(&state.writer, err);
	if (rc != TAU_OK) {
		return rc;
	}
	rpc_active_state = &state;
	rc = tau_vec_init(&state.steering, sizeof(tau_ai_message), err);
	if (rc == TAU_OK) {
		rc = tau_vec_init(&state.follow_up, sizeof(tau_ai_message), err);
	}
	if (rc == TAU_OK) {
		rc = tau_vec_init(&state.deferred, sizeof(char *), err);
	}
	if (rc != TAU_OK) {
		rpc_queue_free(&state.steering);
		rpc_queue_free(&state.follow_up);
		tau_vec_free(&state.deferred);
		rpc_active_state = NULL;
		(void)tau_stdout_writer_close(state.writer, NULL);
		return rc;
	}
	rpc_stop_signal = 0;
	rc = tau_signal_guard_install(&signals, rpc_signal_handler, err);
	if (rc != TAU_OK) {
		rpc_queue_free(&state.steering);
		rpc_queue_free(&state.follow_up);
		tau_vec_free(&state.deferred);
		rpc_active_state = NULL;
		(void)tau_stdout_writer_close(state.writer, NULL);
		return rc;
	}
	rc = rpc_input_init(&input, err);
	if (rc != TAU_OK) {
		tau_signal_guard_restore(&signals);
		rpc_queue_free(&state.steering);
		rpc_queue_free(&state.follow_up);
		tau_vec_free(&state.deferred);
		rpc_active_state = NULL;
		(void)tau_stdout_writer_close(state.writer, NULL);
		return rc;
	}
	state.input = &input;
	tau_stdout_writer_set_failure_cb(state.writer, rpc_writer_failed, &input);
	if (runtime->extension_host != NULL) {
		tau_extension_ui ui;
		tau_error ui_error;

		memset(&ui, 0, sizeof(ui));
		memset(&ui_error, 0, sizeof(ui_error));
		ui.abi_version = TAU_EXTENSION_UI_ABI_VERSION;
		ui.ctx = &state;
		ui.request = rpc_ui_request;
		if (tau_extension_host_set_ui(runtime->extension_host, &ui, &ui_error) !=
			TAU_STATUS_OK) {
			rc = (int)ui_error.code;
			if (err != NULL) {
				err->code = (tau_err_code)ui_error.code;
				err->domain = "rpc";
				(void)snprintf(err->message, sizeof(err->message), "%s",
							   ui_error.message[0] != '\0' ? ui_error.message
														   : "failed to install extension UI");
			}
			goto done;
		}
		ui_installed = true;
	}

	for (;;) {
		char *line;

		if (rpc_stop_signal != 0) {
			break;
		}
		tau_err_clear(err);
		line = rpc_next_line(&state, &input, &eof, err);
		if (line == NULL) {
			if (rpc_stop_signal == 0 && err->code != TAU_OK) {
				rc = err->code;
			}
			break;
		}
		rc = rpc_handle_line(&state, line, err);
		free(line);
		if (rc != TAU_OK) {
			break;
		}
	}
done:
	if (ui_installed) {
		(void)tau_extension_host_set_ui(runtime->extension_host, NULL, NULL);
	}
	rpc_active_state = NULL;
	tau_stdout_writer_set_failure_cb(state.writer, NULL, NULL);
	{
		tau_err close_err;

		tau_err_clear(&close_err);
		if (tau_stdout_writer_close(state.writer, &close_err) != TAU_OK && rc == TAU_OK) {
			rc = close_err.code != TAU_OK ? close_err.code : TAU_ERR_IO;
			if (err != NULL) {
				*err = close_err;
			}
		}
	}
	rpc_input_free(&input);
	tau_signal_guard_restore(&signals);
	rpc_deferred_free(&state);
	rpc_queue_free(&state.steering);
	rpc_queue_free(&state.follow_up);
	return rc;
}
