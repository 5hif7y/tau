#include "platform/stdout_writer.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/thread.h"

#define STDOUT_WRITER_MAX_QUEUED ((size_t)16 * 1024 * 1024)

typedef struct stdout_item {
	char *data;
	size_t len;
	struct stdout_item *next;
} stdout_item;

struct tau_stdout_writer {
	tau_mutex *mutex;
	tau_cond *cond;
	tau_thread *thread;
	stdout_item *head;
	stdout_item *tail;
	size_t queued_bytes;
	bool stop;
	bool failed;
	tau_err error;
	tau_stdout_writer_failure_fn failure_fn;
	void *failure_ctx;
};

static void free_items(stdout_item *item) {
	while (item != NULL) {
		stdout_item *next = item->next;

		free(item->data);
		free(item);
		item = next;
	}
}

static void writer_fail(tau_stdout_writer *writer, const tau_err *err) {
	tau_stdout_writer_failure_fn fn;
	void *ctx;
	bool notify;

	tau_mutex_lock(writer->mutex);
	notify = !writer->failed;
	if (notify) {
		writer->failed = true;
		writer->error = *err;
	}
	fn = writer->failure_fn;
	ctx = writer->failure_ctx;
	tau_mutex_unlock(writer->mutex);
	if (notify && fn != NULL) {
		fn(ctx);
	}
}

static void *writer_thread(void *arg) {
	tau_stdout_writer *writer = (tau_stdout_writer *)arg;

	for (;;) {
		stdout_item *item;

		tau_mutex_lock(writer->mutex);
		while (writer->head == NULL && !writer->stop && !writer->failed) {
			tau_err wait_err;
			tau_err_clear(&wait_err);
			if (tau_cond_wait(writer->cond, writer->mutex, &wait_err) != TAU_OK) {
				tau_mutex_unlock(writer->mutex);
				writer_fail(writer, &wait_err);
				return NULL;
			}
		}
		if (writer->head == NULL) {
			tau_mutex_unlock(writer->mutex);
			break;
		}
		item = writer->head;
		writer->head = item->next;
		if (writer->head == NULL) {
			writer->tail = NULL;
		}
		writer->queued_bytes -= item->len;
		tau_mutex_unlock(writer->mutex);

		if (fwrite(item->data, 1, item->len, stdout) != item->len || fflush(stdout) != 0) {
			tau_err write_err;

			free(item->data);
			free(item);
			tau_err_set(&write_err, TAU_ERR_IO, "stdout", "failed to write stdout");
			writer_fail(writer, &write_err);
			break;
		}
		free(item->data);
		free(item);
	}
	return NULL;
}

int tau_stdout_writer_new(tau_stdout_writer **out, tau_err *err) {
	tau_stdout_writer *writer;
	int rc;

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "stdout", "null writer output");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	writer = (tau_stdout_writer *)calloc(1, sizeof(*writer));
	if (writer == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "stdout", "out of memory creating writer");
		return TAU_ERR_NOMEM;
	}
	rc = tau_mutex_init(&writer->mutex, err);
	if (rc == TAU_OK) {
		rc = tau_cond_init(&writer->cond, err);
	}
	if (rc == TAU_OK) {
		rc = tau_thread_start(&writer->thread, writer_thread, writer, err);
	}
	if (rc != TAU_OK) {
		tau_mutex_free(writer->mutex);
		tau_cond_free(writer->cond);
		free(writer);
		return rc;
	}
	*out = writer;
	return TAU_OK;
}

void tau_stdout_writer_set_failure_cb(tau_stdout_writer *writer,
									  tau_stdout_writer_failure_fn fn, void *ctx) {
	if (writer == NULL) {
		return;
	}
	tau_mutex_lock(writer->mutex);
	writer->failure_fn = fn;
	writer->failure_ctx = ctx;
	tau_mutex_unlock(writer->mutex);
}

int tau_stdout_writer_write(tau_stdout_writer *writer, const char *data, size_t len,
							tau_err *err) {
	stdout_item *item;
	char *copy;
	int rc = TAU_OK;

	if (writer == NULL || (data == NULL && len != 0)) {
		tau_err_set(err, TAU_ERR_INVALID, "stdout", "invalid writer input");
		return TAU_ERR_INVALID;
	}
	if (len == 0) {
		return TAU_OK;
	}
	if (len > STDOUT_WRITER_MAX_QUEUED) {
		tau_err_set(err, TAU_ERR_AGAIN, "stdout", "stdout queue is full");
		return TAU_ERR_AGAIN;
	}
	item = (stdout_item *)calloc(1, sizeof(*item));
	copy = (char *)malloc(len);
	if (item == NULL || copy == NULL) {
		free(item);
		free(copy);
		tau_err_set(err, TAU_ERR_NOMEM, "stdout", "out of memory queuing stdout");
		return TAU_ERR_NOMEM;
	}
	memcpy(copy, data, len);
	item->data = copy;
	item->len = len;

	tau_mutex_lock(writer->mutex);
	if (writer->failed) {
		tau_err copy_err = writer->error;
		tau_mutex_unlock(writer->mutex);
		free(item->data);
		free(item);
		if (err != NULL) {
			*err = copy_err;
		}
		return copy_err.code != TAU_OK ? copy_err.code : TAU_ERR_IO;
	}
	if (writer->queued_bytes > STDOUT_WRITER_MAX_QUEUED - len) {
		tau_mutex_unlock(writer->mutex);
		free(item->data);
		free(item);
		tau_err_set(err, TAU_ERR_AGAIN, "stdout", "stdout queue is full");
		return TAU_ERR_AGAIN;
	}
	if (writer->tail != NULL) {
		writer->tail->next = item;
	} else {
		writer->head = item;
	}
	writer->tail = item;
	writer->queued_bytes += len;
	tau_cond_signal(writer->cond);
	tau_mutex_unlock(writer->mutex);
	return rc;
}

int tau_stdout_writer_close(tau_stdout_writer *writer, tau_err *err) {
	tau_err join_err;
	tau_err writer_err;
	int rc = TAU_OK;

	if (writer == NULL) {
		return TAU_OK;
	}
	tau_mutex_lock(writer->mutex);
	writer->stop = true;
	tau_cond_signal(writer->cond);
	tau_mutex_unlock(writer->mutex);

	tau_err_clear(&join_err);
	if (tau_thread_join(writer->thread, &join_err) != TAU_OK) {
		rc = join_err.code != TAU_OK ? join_err.code : TAU_ERR_IO;
		if (err != NULL) {
			*err = join_err;
		}
	}
	writer->thread = NULL;

	tau_mutex_lock(writer->mutex);
	writer_err = writer->error;
	free_items(writer->head);
	writer->head = NULL;
	writer->tail = NULL;
	writer->queued_bytes = 0;
	tau_mutex_unlock(writer->mutex);

	if (rc == TAU_OK && writer->failed) {
		rc = writer_err.code != TAU_OK ? writer_err.code : TAU_ERR_IO;
		if (err != NULL) {
			*err = writer_err;
		}
	}
	tau_mutex_free(writer->mutex);
	tau_cond_free(writer->cond);
	free(writer);
	return rc;
}
