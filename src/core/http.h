#ifndef TAU_CORE_HTTP_H
#define TAU_CORE_HTTP_H

#include <stdbool.h>
#include <stddef.h>

#include "core/err.h"
#include "core/sched.h"

typedef struct tau_http_client {
	void *impl;
} tau_http_client;

typedef struct tau_http_handle tau_http_handle;

typedef struct {
	const char *method;
	const char *url;
	const char *const *headers;
	const void *body;
	size_t body_len;
	long connect_timeout_ms;
	long total_timeout_ms;
	bool follow_redirects;
	const char *user_agent;
	const char *proxy;
} tau_http_request;

typedef struct {
	void (*on_headers)(const char *data, size_t len, void *ctx);
	void (*on_body)(const char *data, size_t len, void *ctx);
	void (*on_complete)(long status, const tau_err *err, void *ctx);
} tau_http_callbacks;

/*
 * HTTP handles are caller-owned. Free each handle with
 * tau_http_handle_free() after completion or cancellation, and before
 * tau_http_free(). Cancellation from a libcurl callback is deferred until the
 * callback returns.
 */
int tau_http_init(tau_http_client *client, tau_sched *sched, tau_err *err);
void tau_http_free(tau_http_client *client);
tau_http_handle *tau_http_start(tau_http_client *client, const tau_http_request *request,
								const tau_http_callbacks *callbacks, void *ctx, tau_err *err);
void tau_http_cancel(tau_http_handle *handle);
void tau_http_handle_free(tau_http_handle *handle);

#endif
