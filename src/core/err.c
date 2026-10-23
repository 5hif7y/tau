#include "core/err.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void tau_err_clear(tau_err *err) {
	if (err == NULL) {
		return;
	}
	err->code = TAU_OK;
	err->domain = NULL;
	err->message[0] = '\0';
}

void tau_err_set(tau_err *err, tau_err_code code, const char *domain, const char *fmt, ...) {
	va_list args;

	if (err == NULL) {
		return;
	}
	err->code = code;
	err->domain = domain;
	if (fmt == NULL) {
		err->message[0] = '\0';
		return;
	}
	va_start(args, fmt);
	(void)vsnprintf(err->message, sizeof(err->message), fmt, args);
	va_end(args);
}

void tau_err_set_errno(tau_err *err, const char *domain, const char *what) {
	int saved = errno;
	tau_err_set(err, TAU_ERR_IO, domain, "%s: %s", what, strerror(saved));
}

const char *tau_err_code_name(tau_err_code code) {
	switch (code) {
	case TAU_OK:
		return "ok";
	case TAU_ERR_INVALID:
		return "invalid";
	case TAU_ERR_NOMEM:
		return "nomem";
	case TAU_ERR_IO:
		return "io";
	case TAU_ERR_JSON:
		return "json";
	case TAU_ERR_UTF8:
		return "utf8";
	case TAU_ERR_PARSE:
		return "parse";
	case TAU_ERR_STATE:
		return "state";
	case TAU_ERR_PROVIDER:
		return "provider";
	case TAU_ERR_CANCELED:
		return "canceled";
	case TAU_ERR_TIMEOUT:
		return "timeout";
	case TAU_ERR_AGAIN:
		return "again";
	case TAU_ERR_UNSUPPORTED:
		return "unsupported";
	}
	return "unknown";
}
