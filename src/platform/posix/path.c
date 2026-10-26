#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif

#include "platform/path.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
	const char *data;
	size_t len;
} path_segment;

int tau_path_normalize(const char *path, tau_str *out, tau_err *err) {
	path_segment *segments;
	size_t len;
	size_t i;
	size_t count = 0;
	bool absolute;
	int rc = TAU_OK;

	if (path == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "path", "null path or output");
		return TAU_ERR_INVALID;
	}
	len = strlen(path);
	absolute = len != 0 && path[0] == '/';
	segments = (path_segment *)malloc(sizeof(*segments) * (len + 1));
	if (segments == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "path", "out of memory normalizing path");
		return TAU_ERR_NOMEM;
	}
	i = 0;
	while (i < len) {
		size_t start;
		size_t n;

		while (i < len && path[i] == '/') {
			i++;
		}
		start = i;
		while (i < len && path[i] != '/') {
			i++;
		}
		n = i - start;
		if (n == 0 || (n == 1 && path[start] == '.')) {
			continue;
		}
		if (n == 2 && path[start] == '.' && path[start + 1] == '.') {
			if (count > 0 && !(segments[count - 1].len == 2 && memcmp(segments[count - 1].data, "..", 2) == 0)) {
				count--;
			} else if (!absolute) {
				segments[count].data = path + start;
				segments[count].len = n;
				count++;
			}
			continue;
		}
		segments[count].data = path + start;
		segments[count].len = n;
		count++;
	}
	tau_str_clear(out);
	if (absolute) {
		rc = tau_str_append_cstr(out, "/", err);
	}
	for (i = 0; rc == TAU_OK && i < count; i++) {
		if (i != 0) {
			rc = tau_str_append_cstr(out, "/", err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append(out, segments[i].data, segments[i].len, err);
		}
	}
	if (rc == TAU_OK && count == 0 && !absolute) {
		rc = tau_str_append_cstr(out, ".", err);
	}
	free(segments);
	return rc;
}

int tau_path_canonical(const char *path, tau_str *out, tau_err *err) {
	char *resolved;
	int rc;

	if (path == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "path", "null path or output");
		return TAU_ERR_INVALID;
	}
	resolved = realpath(path, NULL);
	if (resolved == NULL) {
		return tau_path_normalize(path, out, err);
	}
	rc = tau_str_set(out, resolved, strlen(resolved), err);
	free(resolved);
	return rc;
}

int tau_path_join(tau_str *out, const char *a, const char *b, tau_err *err) {
	tau_str combined;
	int rc;

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "path", "null output");
		return TAU_ERR_INVALID;
	}
	if (b == NULL || b[0] == '\0') {
		return tau_path_normalize(a != NULL && a[0] != '\0' ? a : ".", out, err);
	}
	if (a == NULL || a[0] == '\0' || tau_path_is_absolute(b)) {
		return tau_path_normalize(b, out, err);
	}
	tau_str_init(&combined);
	rc = tau_str_append_cstr(&combined, a, err);
	if (rc == TAU_OK) {
		size_t len = combined.len;
		if (len != 0 && combined.data[len - 1] != '/') {
			rc = tau_str_append_cstr(&combined, "/", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&combined, b, err);
	}
	if (rc == TAU_OK) {
		rc = tau_path_normalize(tau_str_cstr(&combined), out, err);
	}
	tau_str_free(&combined);
	return rc;
}

int tau_path_dirname(const char *path, tau_str *out, tau_err *err) {
	size_t end;
	size_t i;

	if (path == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "path", "null path or output");
		return TAU_ERR_INVALID;
	}
	end = strlen(path);
	while (end > 1 && path[end - 1] == '/') {
		end--;
	}
	i = end;
	while (i > 0 && path[i - 1] != '/') {
		i--;
	}
	if (i == 0) {
		return tau_str_set(out, ".", 1, err);
	}
	if (i == 1) {
		return tau_str_set(out, "/", 1, err);
	}
	return tau_str_set(out, path, i - 1, err);
}

int tau_path_basename(const char *path, tau_str *out, tau_err *err) {
	size_t end;
	size_t start;

	if (path == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "path", "null path or output");
		return TAU_ERR_INVALID;
	}
	if (path[0] == '\0') {
		return tau_str_set(out, ".", 1, err);
	}
	end = strlen(path);
	while (end > 1 && path[end - 1] == '/') {
		end--;
	}
	if (end == 1 && path[0] == '/') {
		return tau_str_set(out, "/", 1, err);
	}
	start = end;
	while (start > 0 && path[start - 1] != '/') {
		start--;
	}
	return tau_str_set(out, path + start, end - start, err);
}

bool tau_path_is_absolute(const char *path) {
	return path != NULL && path[0] == '/';
}

int tau_path_home(tau_str *out, tau_err *err) {
	const char *home = getenv("HOME");

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "path", "null output");
		return TAU_ERR_INVALID;
	}
	if (home == NULL || home[0] == '\0') {
		tau_err_set(err, TAU_ERR_STATE, "path", "HOME is not set");
		return TAU_ERR_STATE;
	}
	return tau_str_set(out, home, strlen(home), err);
}

int tau_path_expand_tilde(const char *path, tau_str *out, tau_err *err) {
	tau_str expanded;
	int rc;

	if (path == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "path", "null path or output");
		return TAU_ERR_INVALID;
	}
	if (path[0] != '~' || (path[1] != '/' && path[1] != '\0')) {
		return tau_path_normalize(path, out, err);
	}
	tau_str_init(&expanded);
	rc = tau_path_home(&expanded, err);
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&expanded, path + 1, err);
	}
	if (rc == TAU_OK) {
		rc = tau_path_normalize(tau_str_cstr(&expanded), out, err);
	}
	tau_str_free(&expanded);
	return rc;
}
