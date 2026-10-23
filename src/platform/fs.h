#ifndef TAU_PLATFORM_FS_H
#define TAU_PLATFORM_FS_H

#include <stdbool.h>
#include <stddef.h>

#include "core/buf.h"
#include "core/err.h"
#include "core/str.h"

int tau_fs_read_file(const char *path, tau_buf *out, tau_err *err);
int tau_fs_write_file(const char *path, const void *data, size_t len, tau_err *err);
int tau_fs_write_file_mode(const char *path, const void *data, size_t len, unsigned mode,
						   tau_err *err);
bool tau_fs_exists(const char *path);
bool tau_fs_is_dir(const char *path);
int tau_fs_mkdir_p(const char *path, tau_err *err);
int tau_fs_mkdir_p_mode(const char *path, unsigned mode, tau_err *err);
int tau_fs_remove_file(const char *path, tau_err *err);
int tau_fs_temp_dir(tau_str *out, tau_err *err);

#endif
