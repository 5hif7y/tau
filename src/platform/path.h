#ifndef TAU_PLATFORM_PATH_H
#define TAU_PLATFORM_PATH_H

#include <stdbool.h>

#include "core/err.h"
#include "core/str.h"

int tau_path_join(tau_str *out, const char *a, const char *b, tau_err *err);
int tau_path_normalize(const char *path, tau_str *out, tau_err *err);
/* Resolve symlinks when possible, falling back to lexical normalization. */
int tau_path_canonical(const char *path, tau_str *out, tau_err *err);
int tau_path_dirname(const char *path, tau_str *out, tau_err *err);
int tau_path_basename(const char *path, tau_str *out, tau_err *err);
bool tau_path_is_absolute(const char *path);
int tau_path_home(tau_str *out, tau_err *err);
int tau_path_expand_tilde(const char *path, tau_str *out, tau_err *err);

#endif
