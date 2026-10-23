#include "platform/fs.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

int tau_fs_read_file(const char *path, tau_buf *out, tau_err *err) {
	FILE *file;
	unsigned char chunk[65536];
	size_t n;

	if (path == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "fs", "null path or buffer");
		return TAU_ERR_INVALID;
	}
	file = fopen(path, "rb");
	if (file == NULL) {
		tau_err_set_errno(err, "fs", path);
		return TAU_ERR_IO;
	}
	tau_buf_clear(out);
	while ((n = fread(chunk, 1, sizeof(chunk), file)) > 0) {
		if (tau_buf_append(out, chunk, n, err) != TAU_OK) {
			int rc = err != NULL ? err->code : TAU_ERR_NOMEM;
			(void)fclose(file);
			return rc;
		}
	}
	if (ferror(file)) {
		tau_err_set(err, TAU_ERR_IO, "fs", "failed reading %s", path);
		(void)fclose(file);
		return TAU_ERR_IO;
	}
	(void)fclose(file);
	return TAU_OK;
}

int tau_fs_write_file(const char *path, const void *data, size_t len, tau_err *err) {
	FILE *file;

	if (path == NULL || (data == NULL && len != 0)) {
		tau_err_set(err, TAU_ERR_INVALID, "fs", "null path or data");
		return TAU_ERR_INVALID;
	}
	file = fopen(path, "wb");
	if (file == NULL) {
		tau_err_set_errno(err, "fs", path);
		return TAU_ERR_IO;
	}
	if (len != 0 && fwrite(data, 1, len, file) != len) {
		tau_err_set_errno(err, "fs", path);
		(void)fclose(file);
		return TAU_ERR_IO;
	}
	if (fflush(file) != 0) {
		tau_err_set_errno(err, "fs", path);
		(void)fclose(file);
		return TAU_ERR_IO;
	}
	if (fclose(file) != 0) {
		tau_err_set_errno(err, "fs", path);
		return TAU_ERR_IO;
	}
	return TAU_OK;
}

int tau_fs_write_file_mode(const char *path, const void *data, size_t len, unsigned mode,
						   tau_err *err) {
	int fd;
	size_t offset = 0;

	if (path == NULL || (data == NULL && len != 0)) {
		tau_err_set(err, TAU_ERR_INVALID, "fs", "null path or data");
		return TAU_ERR_INVALID;
	}
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, (mode_t)(mode & 0777u));
	if (fd < 0) {
		tau_err_set_errno(err, "fs", path);
		return TAU_ERR_IO;
	}
	if (fchmod(fd, (mode_t)(mode & 0777u)) != 0) {
		tau_err_set_errno(err, "fs", path);
		(void)close(fd);
		return TAU_ERR_IO;
	}
	while (offset < len) {
		ssize_t written = write(fd, (const unsigned char *)data + offset, len - offset);

		if (written < 0) {
			if (errno == EINTR) {
				continue;
			}
			tau_err_set_errno(err, "fs", path);
			(void)close(fd);
			return TAU_ERR_IO;
		}
		if (written == 0) {
			tau_err_set(err, TAU_ERR_IO, "fs", "short write to %s", path);
			(void)close(fd);
			return TAU_ERR_IO;
		}
		offset += (size_t)written;
	}
	if (close(fd) != 0) {
		tau_err_set_errno(err, "fs", path);
		return TAU_ERR_IO;
	}
	return TAU_OK;
}

bool tau_fs_exists(const char *path) {
	struct stat st;

	if (path == NULL) {
		return false;
	}
	return stat(path, &st) == 0;
}

bool tau_fs_is_dir(const char *path) {
	struct stat st;

	if (path == NULL) {
		return false;
	}
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int tau_fs_mkdir_one(const char *path, unsigned mode, tau_err *err) {
	if (mkdir(path, (mode_t)(mode & 0777u)) == 0) {
		return TAU_OK;
	}
	if (errno == EEXIST && tau_fs_is_dir(path)) {
		return TAU_OK;
	}
	tau_err_set_errno(err, "fs", path);
	return TAU_ERR_IO;
}

int tau_fs_mkdir_p_mode(const char *path, unsigned mode, tau_err *err) {
	char *copy;
	size_t len;
	size_t i;
	int rc = TAU_OK;

	if (path == NULL || path[0] == '\0') {
		tau_err_set(err, TAU_ERR_INVALID, "fs", "empty path");
		return TAU_ERR_INVALID;
	}
	len = strlen(path);
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "fs", "out of memory copying path");
		return TAU_ERR_NOMEM;
	}
	memcpy(copy, path, len + 1);
	for (i = 1; i < len; i++) {
		if (copy[i] != '/') {
			continue;
		}
		copy[i] = '\0';
		rc = tau_fs_mkdir_one(copy, mode, err);
		copy[i] = '/';
		if (rc != TAU_OK) {
			free(copy);
			return rc;
		}
	}
	rc = tau_fs_mkdir_one(copy, mode, err);
	free(copy);
	return rc;
}

int tau_fs_mkdir_p(const char *path, tau_err *err) {
	return tau_fs_mkdir_p_mode(path, 0777u, err);
}

int tau_fs_remove_file(const char *path, tau_err *err) {
	if (path == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "fs", "null path");
		return TAU_ERR_INVALID;
	}
	if (unlink(path) != 0) {
		tau_err_set_errno(err, "fs", path);
		return TAU_ERR_IO;
	}
	return TAU_OK;
}

int tau_fs_temp_dir(tau_str *out, tau_err *err) {
	const char *base = getenv("TMPDIR");
	char *template;
	char *created;
	size_t base_len;

	if (out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "fs", "null output");
		return TAU_ERR_INVALID;
	}
	if (base == NULL || base[0] == '\0') {
		base = "/tmp";
	}
	base_len = strlen(base);
	template = (char *)malloc(base_len + sizeof("/tau-XXXXXX") + 1);
	if (template == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "fs", "out of memory building temp path");
		return TAU_ERR_NOMEM;
	}
	if (base[base_len - 1] == '/') {
		memcpy(template, base, base_len);
		template[base_len] = '\0';
	} else {
		memcpy(template, base, base_len);
		template[base_len] = '/';
		template[base_len + 1] = '\0';
	}
	strcat(template, "tau-XXXXXX");
	created = mkdtemp(template);
	if (created == NULL) {
		tau_err_set_errno(err, "fs", "mkdtemp");
		free(template);
		return TAU_ERR_IO;
	}
	if (tau_str_set(out, created, strlen(created), err) != TAU_OK) {
		int rc = err != NULL ? err->code : TAU_ERR_NOMEM;
		free(template);
		return rc;
	}
	free(template);
	return TAU_OK;
}
