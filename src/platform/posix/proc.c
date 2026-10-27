#include "platform/proc.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

long tau_proc_pid(void) {
	return (long)getpid();
}

int tau_proc_cwd(tau_str *out, tau_err *err) {
	size_t cap = 256;
	char *buffer = (char *)malloc(cap);

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "proc", "null output");
		return TAU_ERR_INVALID;
	}
	if (buffer == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "proc", "out of memory reading cwd");
		return TAU_ERR_NOMEM;
	}
	for (;;) {
		char *next;

		if (getcwd(buffer, cap) != NULL) {
			break;
		}
		if (errno != ERANGE) {
			tau_err_set_errno(err, "proc", "getcwd");
			free(buffer);
			return TAU_ERR_IO;
		}
		if (cap > ((size_t)-1) / 2) {
			tau_err_set(err, TAU_ERR_NOMEM, "proc", "cwd path too long");
			free(buffer);
			return TAU_ERR_NOMEM;
		}
		cap *= 2;
		next = (char *)realloc(buffer, cap);
		if (next == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "proc", "out of memory reading cwd");
			free(buffer);
			return TAU_ERR_NOMEM;
		}
		buffer = next;
	}
	if (tau_str_set(out, buffer, strlen(buffer), err) != TAU_OK) {
		int rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		free(buffer);
		return rc;
	}
	free(buffer);
	return TAU_OK;
}

#if defined(__APPLE__)

int tau_proc_exe(tau_str *out, tau_err *err) {
	uint32_t size = 1024;
	char *buffer = (char *)malloc(size);
	char *resolved;

	if (out == NULL || buffer == NULL) {
		free(buffer);
		tau_err_set(err, TAU_ERR_NOMEM, "proc", "out of memory reading executable path");
		return TAU_ERR_NOMEM;
	}
	while (_NSGetExecutablePath(buffer, &size) != 0) {
		char *next = (char *)realloc(buffer, size);
		if (next == NULL) {
			free(buffer);
			tau_err_set(err, TAU_ERR_NOMEM, "proc", "out of memory reading executable path");
			return TAU_ERR_NOMEM;
		}
		buffer = next;
	}
	resolved = realpath(buffer, NULL);
	if (resolved == NULL) {
		tau_err_set_errno(err, "proc", "realpath");
		free(buffer);
		return TAU_ERR_IO;
	}
	if (tau_str_set(out, resolved, strlen(resolved), err) != TAU_OK) {
		int rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		free(resolved);
		free(buffer);
		return rc;
	}
	free(resolved);
	free(buffer);
	return TAU_OK;
}

#else

int tau_proc_exe(tau_str *out, tau_err *err) {
	size_t cap = 256;
	char *buffer = (char *)malloc(cap);

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "proc", "null output");
		return TAU_ERR_INVALID;
	}

	if (buffer == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "proc", "out of memory reading executable path");
		return TAU_ERR_NOMEM;
	}
	for (;;) {
		ssize_t n = readlink("/proc/self/exe", buffer, cap - 1);
		char *next;

		if (n < 0) {
			tau_err_set_errno(err, "proc", "readlink /proc/self/exe");
			free(buffer);
			return TAU_ERR_IO;
		}
		if ((size_t)n < cap - 1) {
			buffer[n] = '\0';
			break;
		}
		if (cap > ((size_t)-1) / 2) {
			tau_err_set(err, TAU_ERR_NOMEM, "proc", "executable path too long");
			free(buffer);
			return TAU_ERR_NOMEM;
		}
		cap *= 2;
		next = (char *)realloc(buffer, cap);
		if (next == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "proc", "out of memory reading executable path");
			free(buffer);
			return TAU_ERR_NOMEM;
		}
		buffer = next;
	}
	if (tau_str_set(out, buffer, strlen(buffer), err) != TAU_OK) {
		int rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		free(buffer);
		return rc;
	}
	free(buffer);
	return TAU_OK;
}

#endif

static unsigned elapsed_ms(const struct timespec *start) {
	struct timespec now;
	long long seconds;
	long long nanos;

	if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
		return 0;
	}
	seconds = (long long)now.tv_sec - (long long)start->tv_sec;
	nanos = (long long)now.tv_nsec - (long long)start->tv_nsec;
	if (nanos < 0) {
		seconds--;
		nanos += 1000000000LL;
	}
	if (seconds < 0) {
		return 0;
	}
	if (seconds > (long long)((unsigned)-1) / 1000) {
		return (unsigned)-1;
	}
	return (unsigned)(seconds * 1000 + nanos / 1000000);
}

static int proc_run_impl(const char *command, const char *cwd, unsigned timeout_ms,
						 tau_buf *output, tau_proc_output_fn on_output, void *output_ctx,
						 tau_proc_abort_fn should_abort, void *abort_ctx, int *exit_code,
						 bool *cancelled, tau_err *err) {
	int fds[2];
	pid_t pid;
	int status = 0;
	int code = -1;
	bool timed_out = false;
	bool was_cancelled = false;
	bool read_failed = false;
	struct timespec started;
	unsigned char chunk[65536];
	int rc = TAU_OK;

	if (command == NULL || cwd == NULL || exit_code == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "proc", "null command, cwd, or exit code");
		return TAU_ERR_INVALID;
	}
	if (output != NULL) {
		tau_buf_clear(output);
	}
	*exit_code = -1;
	if (cancelled != NULL) {
		*cancelled = false;
	}
	if (pipe(fds) != 0) {
		tau_err_set_errno(err, "proc", "pipe");
		return TAU_ERR_IO;
	}
	if (clock_gettime(CLOCK_MONOTONIC, &started) != 0) {
		tau_err_set_errno(err, "proc", "clock_gettime");
		(void)close(fds[0]);
		(void)close(fds[1]);
		return TAU_ERR_IO;
	}
	pid = fork();
	if (pid < 0) {
		tau_err_set_errno(err, "proc", "fork");
		(void)close(fds[0]);
		(void)close(fds[1]);
		return TAU_ERR_IO;
	}
	if (pid == 0) {
		(void)setpgid(0, 0);
		if (dup2(fds[1], STDOUT_FILENO) < 0 || dup2(fds[1], STDERR_FILENO) < 0) {
			_exit(127);
		}
		(void)close(fds[0]);
		(void)close(fds[1]);
		if (chdir(cwd) != 0) {
			_exit(127);
		}
		execl("/bin/bash", "bash", "-c", command, (char *)NULL);
		_exit(127);
	}
	(void)close(fds[1]);
	(void)setpgid(pid, pid);
	{
		int flags = fcntl(fds[0], F_GETFL, 0);

		if (flags >= 0) {
			(void)fcntl(fds[0], F_SETFL, flags | O_NONBLOCK);
		}
	}
	for (;;) {
		struct pollfd pfd;
		int poll_timeout = -1;
		int poll_result;
		ssize_t n;

		if (should_abort != NULL && should_abort(abort_ctx)) {
			was_cancelled = true;
			break;
		}
		if (timeout_ms != 0) {
			unsigned elapsed = elapsed_ms(&started);

			if (elapsed >= timeout_ms) {
				timed_out = true;
				break;
			}
			{
				unsigned remaining = timeout_ms - elapsed;

				poll_timeout = remaining > 2147483647u ? 2147483647 : (int)remaining;
			}
		}
		if (should_abort != NULL && (poll_timeout < 0 || poll_timeout > 100)) {
			poll_timeout = 100;
		}
		pfd.fd = fds[0];
		pfd.events = POLLIN;
		pfd.revents = 0;
		poll_result = poll(&pfd, 1, poll_timeout);
		if (poll_result < 0) {
			if (errno == EINTR) {
				continue;
			}
			tau_err_set_errno(err, "proc", "poll");
			read_failed = true;
			break;
		}
		if (poll_result == 0) {
			if (timeout_ms != 0 && elapsed_ms(&started) >= timeout_ms) {
				timed_out = true;
				break;
			}
			continue;
		}
		n = read(fds[0], chunk, sizeof(chunk));
		if (n > 0) {
			if (output != NULL &&
				tau_buf_append(output, chunk, (size_t)n, err) != TAU_OK) {
				rc = TAU_ERR_NOMEM;
				break;
			}
			if (on_output != NULL) {
				rc = on_output(chunk, (size_t)n, output_ctx);
				if (rc != TAU_OK) {
					break;
				}
			}
			continue;
		}
		if (n == 0) {
			break;
		}
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
			continue;
		}
		tau_err_set_errno(err, "proc", "read");
		read_failed = true;
		break;
	}
	if (timed_out || was_cancelled || rc != TAU_OK || read_failed) {
		if (kill(-pid, SIGKILL) != 0) {
			(void)kill(pid, SIGKILL);
		}
	}
	(void)close(fds[0]);
	for (;;) {
		pid_t waited = waitpid(pid, &status, 0);

		if (waited == pid) {
			break;
		}
		if (waited < 0 && errno == EINTR) {
			continue;
		}
		if (waited < 0) {
			tau_err_set_errno(err, "proc", "waitpid");
			read_failed = true;
		}
		break;
	}
	if (WIFEXITED(status)) {
		code = WEXITSTATUS(status);
	} else if (WIFSIGNALED(status)) {
		code = 128 + WTERMSIG(status);
	}
	*exit_code = code;
	if (cancelled != NULL) {
		*cancelled = was_cancelled;
	}
	if (timed_out) {
		tau_err_set(err, TAU_ERR_TIMEOUT, "proc", "command timed out after %u ms", timeout_ms);
		return TAU_ERR_TIMEOUT;
	}
	if (rc != TAU_OK) {
		return rc;
	}
	if (read_failed) {
		return err != NULL ? err->code : TAU_ERR_IO;
	}
	return TAU_OK;
}

int tau_proc_run(const char *command, const char *cwd, unsigned timeout_ms, tau_buf *output,
				 int *exit_code, tau_err *err) {
	if (output == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "proc", "null output");
		return TAU_ERR_INVALID;
	}
	return proc_run_impl(command, cwd, timeout_ms, output, NULL, NULL, NULL, NULL, exit_code,
						 NULL, err);
}

int tau_proc_run_stream(const char *command, const char *cwd, unsigned timeout_ms,
						tau_proc_output_fn on_output, void *output_ctx,
						tau_proc_abort_fn should_abort, void *abort_ctx,
						int *exit_code, bool *cancelled, tau_err *err) {
	return proc_run_impl(command, cwd, timeout_ms, NULL, on_output, output_ctx, should_abort,
						 abort_ctx, exit_code, cancelled, err);
}
