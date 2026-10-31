#ifndef TAU_PLATFORM_STDOUT_WRITER_H
#define TAU_PLATFORM_STDOUT_WRITER_H

#include <stddef.h>

#include "core/err.h"

/*
 * Queued stdout writer. Writes are copied into an in-memory queue and drained
 * by a dedicated thread, so a slow stdout consumer does not block the agent.
 * The queue is bounded; when it is full, writes fail with TAU_ERR_AGAIN instead
 * of blocking. close() drains the queue, joins the thread and frees the writer.
 */
typedef struct tau_stdout_writer tau_stdout_writer;
typedef void (*tau_stdout_writer_failure_fn)(void *ctx);

int tau_stdout_writer_new(tau_stdout_writer **out, tau_err *err);
void tau_stdout_writer_set_failure_cb(tau_stdout_writer *writer,
									  tau_stdout_writer_failure_fn fn, void *ctx);
int tau_stdout_writer_write(tau_stdout_writer *writer, const char *data, size_t len,
							tau_err *err);
int tau_stdout_writer_close(tau_stdout_writer *writer, tau_err *err);

#endif
