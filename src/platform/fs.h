#ifndef TAU_PLATFORM_FS_H
#define TAU_PLATFORM_FS_H

#include <stdbool.h>
#include <stddef.h>

#include "core/buf.h"
#include "core/err.h"
#include "core/str.h"

typedef struct {
	char *name;
	bool is_dir;
	bool is_symlink;
} tau_fs_dir_entry;

int tau_fs_read_file(const char *path, tau_buf *out, tau_err *err);
int tau_fs_write_file(const char *path, const void *data, size_t len, tau_err *err);
int tau_fs_write_file_mode(const char *path, const void *data, size_t len, unsigned mode,
						   tau_err *err);
int tau_fs_write_file_exclusive(const char *path, const void *data, size_t len, unsigned mode,
								tau_err *err);
int tau_fs_append_file(const char *path, const void *data, size_t len, tau_err *err);
bool tau_fs_exists(const char *path);
bool tau_fs_is_dir(const char *path);
int tau_fs_list_dir(const char *path, tau_fs_dir_entry **entries, size_t *count, tau_err *err);
void tau_fs_dir_entries_free(tau_fs_dir_entry *entries, size_t count);
int tau_fs_mkdir_p(const char *path, tau_err *err);
int tau_fs_mkdir_p_mode(const char *path, unsigned mode, tau_err *err);
int tau_fs_remove_file(const char *path, tau_err *err);
int tau_fs_temp_dir(tau_str *out, tau_err *err);

#endif
