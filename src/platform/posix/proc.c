#include "platform/proc.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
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
