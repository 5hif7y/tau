#ifndef TAU_CORE_ERR_H
#define TAU_CORE_ERR_H

#include <stddef.h>

#if defined(__GNUC__) || defined(__clang__)
#define TAU_PRINTF(fmt_index, args_index) __attribute__((format(printf, fmt_index, args_index)))
#else
#define TAU_PRINTF(fmt_index, args_index)
#endif

typedef enum {
	TAU_OK = 0,
	TAU_ERR_INVALID = 1,
	TAU_ERR_NOMEM,
	TAU_ERR_IO,
	TAU_ERR_JSON,
	TAU_ERR_UTF8,
	TAU_ERR_PARSE,
	TAU_ERR_STATE,
	TAU_ERR_PROVIDER,
	TAU_ERR_CANCELED,
	TAU_ERR_TIMEOUT,
	TAU_ERR_AGAIN,
	TAU_ERR_UNSUPPORTED
} tau_err_code;

typedef struct {
	tau_err_code code;
	const char *domain;
	char message[512];
} tau_err;

void tau_err_clear(tau_err *err);
void tau_err_set(tau_err *err, tau_err_code code, const char *domain, const char *fmt, ...) TAU_PRINTF(4, 5);
void tau_err_set_errno(tau_err *err, const char *domain, const char *what);
const char *tau_err_code_name(tau_err_code code);

#endif
