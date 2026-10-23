#include "core/http.h"

#include <curl/curl.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "platform/time.h"

struct tau_http_handle {
	tau_http_client *client;
	CURL *easy;
	struct curl_slist *headers;
	tau_http_callbacks callbacks;
	void *ctx;
	char *method;
	char *url;
	char *user_agent;
	unsigned char *body;
	size_t body_len;
	bool done;
	bool canceled;
	bool in_callback;
	struct tau_http_handle *prev;
	struct tau_http_handle *next;
};

typedef struct {
	tau_sched *sched;
	CURLM *multi;
	tau_http_handle *active;
	uint64_t timer_id;
	bool timer_active;
} tau_http_impl;

static void http_check(tau_http_impl *impl);
static void http_reap_cancelled(tau_http_impl *impl);

static tau_http_impl *client_impl(tau_http_client *client) {
	return client != NULL ? (tau_http_impl *)client->impl : NULL;
}

static char *dup_string(const char *text) {
	size_t len;
	char *copy;

	if (text == NULL) {
		return NULL;
	}
	len = strlen(text) + 1;
	copy = (char *)malloc(len);
	if (copy == NULL) {
		return NULL;
	}
	memcpy(copy, text, len);
	return copy;
}

static void http_unlink(tau_http_impl *impl, tau_http_handle *handle) {
	if (handle->prev != NULL) {
		handle->prev->next = handle->next;
	} else {
		impl->active = handle->next;
	}
	if (handle->next != NULL) {
		handle->next->prev = handle->prev;
	}
	handle->prev = NULL;
	handle->next = NULL;
}

static void http_release(tau_http_handle *handle) {
	if (handle == NULL) {
		return;
	}
	if (handle->easy != NULL) {
		curl_easy_cleanup(handle->easy);
	}
	curl_slist_free_all(handle->headers);
	free(handle->method);
	free(handle->url);
	free(handle->user_agent);
	free(handle->body);
	free(handle);
}

static size_t http_on_header(char *data, size_t size, size_t count, void *userdata) {
	tau_http_handle *handle = (tau_http_handle *)userdata;
	size_t len;

	if (size != 0 && count > ((size_t)-1) / size) {
		return 0;
	}
	len = size * count;
	if (handle->callbacks.on_headers != NULL) {
		handle->in_callback = true;
		handle->callbacks.on_headers(data, len, handle->ctx);
		handle->in_callback = false;
	}
	return len;
}

static size_t http_on_body(char *data, size_t size, size_t count, void *userdata) {
	tau_http_handle *handle = (tau_http_handle *)userdata;
	size_t len;

	if (size != 0 && count > ((size_t)-1) / size) {
		return 0;
	}
	len = size * count;
	if (handle->callbacks.on_body != NULL) {
		handle->in_callback = true;
		handle->callbacks.on_body(data, len, handle->ctx);
		handle->in_callback = false;
	}
	return len;
}

static int http_on_progress(void *userdata, curl_off_t dltotal, curl_off_t dlnow,
							curl_off_t ultotal, curl_off_t ulnow) {
	tau_http_handle *handle = (tau_http_handle *)userdata;

	(void)dltotal;
	(void)dlnow;
	(void)ultotal;
	(void)ulnow;
	return handle->canceled ? 1 : 0;
}

static void http_on_timer(void *ctx) {
	tau_http_impl *impl = (tau_http_impl *)ctx;
	int running = 0;

	impl->timer_active = false;
	impl->timer_id = 0;
	(void)curl_multi_socket_action(impl->multi, CURL_SOCKET_TIMEOUT, 0, &running);
	http_check(impl);
	http_reap_cancelled(impl);
}

static int http_on_timer_set(CURLM *multi, long timeout_ms, void *userp) {
	tau_http_impl *impl = (tau_http_impl *)userp;
	uint64_t id;

	(void)multi;
	if (impl->timer_active) {
		(void)tau_sched_cancel_timer(impl->sched, impl->timer_id);
		impl->timer_active = false;
		impl->timer_id = 0;
	}
	if (timeout_ms < 0) {
		return 0;
	}
	if (tau_sched_timer(impl->sched, tau_now_ms() + (uint64_t)timeout_ms, http_on_timer, impl, &id,
						NULL) != TAU_OK) {
		return -1;
	}
	impl->timer_id = id;
	impl->timer_active = true;
	return 0;
}

static void http_on_socket(int fd, short revents, void *ctx) {
	tau_http_impl *impl = (tau_http_impl *)ctx;
	int events = 0;
	int running = 0;

	if (revents & (POLLIN | POLLPRI)) {
		events |= CURL_CSELECT_IN;
	}
	if (revents & POLLOUT) {
		events |= CURL_CSELECT_OUT;
	}
	if (revents & (POLLERR | POLLHUP | POLLNVAL)) {
		events |= CURL_CSELECT_ERR;
	}
	(void)curl_multi_socket_action(impl->multi, (curl_socket_t)fd, events, &running);
	http_check(impl);
	http_reap_cancelled(impl);
}

static int http_on_socket_set(CURL *easy, curl_socket_t socket_fd, int what, void *userp,
							  void *socketp) {
	tau_http_impl *impl = (tau_http_impl *)userp;
	short events = 0;

	(void)easy;
	(void)socketp;
	if (what == CURL_POLL_REMOVE || what == CURL_POLL_NONE) {
		(void)tau_sched_unwatch(impl->sched, (int)socket_fd);
		return 0;
	}
	if (what == CURL_POLL_IN || what == CURL_POLL_INOUT) {
		events |= POLLIN;
	}
	if (what == CURL_POLL_OUT || what == CURL_POLL_INOUT) {
		events |= POLLOUT;
	}
	if (events == 0) {
		events = POLLIN;
	}
	if (tau_sched_watch(impl->sched, (int)socket_fd, events, http_on_socket, impl, NULL) != TAU_OK) {
		return -1;
	}
	return 0;
}

static tau_err_code http_err_code(CURLcode result) {
	switch (result) {
	case CURLE_OK:
		return TAU_OK;
	case CURLE_OPERATION_TIMEDOUT:
		return TAU_ERR_TIMEOUT;
	case CURLE_ABORTED_BY_CALLBACK:
		return TAU_ERR_CANCELED;
	default:
		return TAU_ERR_IO;
	}
}

static void http_reap_cancelled(tau_http_impl *impl) {
	tau_http_handle *handle = impl->active;

	while (handle != NULL) {
		tau_http_handle *next = handle->next;

		if (handle->canceled && !handle->done) {
			handle->done = true;
			http_unlink(impl, handle);
			if (handle->easy != NULL) {
				(void)curl_multi_remove_handle(impl->multi, handle->easy);
			}
		}
		handle = next;
	}
}

static void http_check(tau_http_impl *impl) {
	CURLMsg *message;
	int queued = 0;

	while ((message = curl_multi_info_read(impl->multi, &queued)) != NULL) {
		tau_http_handle *handle;
		CURL *easy;
		char *private_ptr = NULL;
		long status = 0;
		tau_err err;

		if (message->msg != CURLMSG_DONE) {
			continue;
		}
		easy = message->easy_handle;
		(void)curl_easy_getinfo(easy, CURLINFO_PRIVATE, &private_ptr);
		handle = (tau_http_handle *)(void *)private_ptr;
		if (handle == NULL) {
			continue;
		}
		handle->done = true;
		http_unlink(impl, handle);
		(void)curl_multi_remove_handle(impl->multi, easy);
		if (handle->canceled) {
			continue;
		}
		(void)curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status);
		tau_err_clear(&err);
		if (message->data.result != CURLE_OK) {
			tau_err_set(&err, http_err_code(message->data.result), "http", "%s",
						curl_easy_strerror(message->data.result));
		}
		if (handle->callbacks.on_complete != NULL) {
			handle->callbacks.on_complete(status, &err, handle->ctx);
		}
	}
}

int tau_http_init(tau_http_client *client, tau_sched *sched, tau_err *err) {
	tau_http_impl *impl;
	CURLMcode multi_rc;

	if (client == NULL || sched == NULL || sched->impl == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "http", "invalid client or scheduler");
		return TAU_ERR_INVALID;
	}
	client->impl = NULL;
	if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
		tau_err_set(err, TAU_ERR_STATE, "http", "failed to initialize libcurl");
		return TAU_ERR_STATE;
	}
	impl = (tau_http_impl *)calloc(1, sizeof(*impl));
	if (impl == NULL) {
		curl_global_cleanup();
		tau_err_set(err, TAU_ERR_NOMEM, "http", "out of memory allocating HTTP client");
		return TAU_ERR_NOMEM;
	}
	impl->sched = sched;
	impl->multi = curl_multi_init();
	if (impl->multi == NULL) {
		free(impl);
		curl_global_cleanup();
		tau_err_set(err, TAU_ERR_STATE, "http", "failed to initialize curl multi");
		return TAU_ERR_STATE;
	}
	multi_rc = curl_multi_setopt(impl->multi, CURLMOPT_SOCKETFUNCTION, http_on_socket_set);
	if (multi_rc == CURLM_OK) {
		multi_rc = curl_multi_setopt(impl->multi, CURLMOPT_SOCKETDATA, impl);
	}
	if (multi_rc == CURLM_OK) {
		multi_rc = curl_multi_setopt(impl->multi, CURLMOPT_TIMERFUNCTION, http_on_timer_set);
	}
	if (multi_rc == CURLM_OK) {
		multi_rc = curl_multi_setopt(impl->multi, CURLMOPT_TIMERDATA, impl);
	}
	if (multi_rc != CURLM_OK) {
		curl_multi_cleanup(impl->multi);
		free(impl);
		curl_global_cleanup();
		tau_err_set(err, TAU_ERR_STATE, "http", "failed to configure curl multi: %s",
					curl_multi_strerror(multi_rc));
		return TAU_ERR_STATE;
	}
	client->impl = impl;
	return TAU_OK;
}

void tau_http_free(tau_http_client *client) {
	tau_http_impl *impl = client_impl(client);

	if (impl == NULL) {
		return;
	}
	if (impl->timer_active) {
		(void)tau_sched_cancel_timer(impl->sched, impl->timer_id);
		impl->timer_active = false;
	}
	while (impl->active != NULL) {
		tau_http_handle *handle = impl->active;

		impl->active = handle->next;
		if (impl->active != NULL) {
			impl->active->prev = NULL;
		}
		handle->prev = NULL;
		handle->next = NULL;
		handle->done = true;
		handle->canceled = true;
		if (handle->easy != NULL) {
			(void)curl_multi_remove_handle(impl->multi, handle->easy);
			curl_easy_cleanup(handle->easy);
			handle->easy = NULL;
		}
		handle->client = NULL;
	}
	curl_multi_cleanup(impl->multi);
	curl_global_cleanup();
	free(impl);
	client->impl = NULL;
}

tau_http_handle *tau_http_start(tau_http_client *client, const tau_http_request *request,
								const tau_http_callbacks *callbacks, void *ctx, tau_err *err) {
	tau_http_impl *impl = client_impl(client);
	tau_http_handle *handle;
	const char *method;
	CURLcode rc = CURLE_OK;
	CURLMcode multi_rc;
	const char *const *header;

	if (impl == NULL || request == NULL || request->url == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "http", "invalid request");
		return NULL;
	}
	handle = (tau_http_handle *)calloc(1, sizeof(*handle));
	if (handle == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "http", "out of memory allocating request");
		return NULL;
	}
	handle->client = client;
	if (callbacks != NULL) {
		handle->callbacks = *callbacks;
	}
	handle->ctx = ctx;
	method = request->method != NULL ? request->method : "GET";
	handle->method = dup_string(method);
	handle->url = dup_string(request->url);
	handle->user_agent = dup_string(request->user_agent);
	if (handle->method == NULL || handle->url == NULL ||
		(request->user_agent != NULL && handle->user_agent == NULL)) {
		tau_err_set(err, TAU_ERR_NOMEM, "http", "out of memory copying request");
		http_release(handle);
		return NULL;
	}
	if (request->body_len != 0) {
		if (request->body == NULL) {
			tau_err_set(err, TAU_ERR_INVALID, "http", "body is null");
			http_release(handle);
			return NULL;
		}
		handle->body = (unsigned char *)malloc(request->body_len);
		if (handle->body == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "http", "out of memory copying body");
			http_release(handle);
			return NULL;
		}
		memcpy(handle->body, request->body, request->body_len);
		handle->body_len = request->body_len;
	}
	for (header = request->headers; header != NULL && *header != NULL; header++) {
		struct curl_slist *next = curl_slist_append(handle->headers, *header);

		if (next == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "http", "out of memory copying headers");
			http_release(handle);
			return NULL;
		}
		handle->headers = next;
	}
	handle->easy = curl_easy_init();
	if (handle->easy == NULL) {
		tau_err_set(err, TAU_ERR_STATE, "http", "failed to initialize curl easy handle");
		http_release(handle);
		return NULL;
	}
#define HTTP_SETOPT(option, value)                                                                  \
	do {                                                                                            \
		rc = curl_easy_setopt(handle->easy, (option), (value));                                     \
		if (rc != CURLE_OK) {                                                                       \
			goto fail;                                                                             \
		}                                                                                           \
	} while (0)
	HTTP_SETOPT(CURLOPT_URL, handle->url);
	HTTP_SETOPT(CURLOPT_PRIVATE, handle);
	HTTP_SETOPT(CURLOPT_NOSIGNAL, 1L);
	HTTP_SETOPT(CURLOPT_WRITEFUNCTION, http_on_body);
	HTTP_SETOPT(CURLOPT_WRITEDATA, handle);
	HTTP_SETOPT(CURLOPT_HEADERFUNCTION, http_on_header);
	HTTP_SETOPT(CURLOPT_HEADERDATA, handle);
	HTTP_SETOPT(CURLOPT_XFERINFOFUNCTION, http_on_progress);
	HTTP_SETOPT(CURLOPT_XFERINFODATA, handle);
	HTTP_SETOPT(CURLOPT_NOPROGRESS, 0L);
	HTTP_SETOPT(CURLOPT_FOLLOWLOCATION, request->follow_redirects ? 1L : 0L);
	HTTP_SETOPT(CURLOPT_CUSTOMREQUEST, handle->method);
	if (handle->body_len != 0 || strcmp(handle->method, "POST") == 0) {
		HTTP_SETOPT(CURLOPT_POSTFIELDS, handle->body);
		HTTP_SETOPT(CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)handle->body_len);
	}
	if (handle->headers != NULL) {
		HTTP_SETOPT(CURLOPT_HTTPHEADER, handle->headers);
	}
	if (request->connect_timeout_ms > 0) {
		HTTP_SETOPT(CURLOPT_CONNECTTIMEOUT_MS, request->connect_timeout_ms);
	}
	if (request->total_timeout_ms > 0) {
		HTTP_SETOPT(CURLOPT_TIMEOUT_MS, request->total_timeout_ms);
	}
	if (handle->user_agent != NULL) {
		HTTP_SETOPT(CURLOPT_USERAGENT, handle->user_agent);
	}
	if (request->proxy != NULL && request->proxy[0] != '\0') {
		HTTP_SETOPT(CURLOPT_PROXY, request->proxy);
	}
	HTTP_SETOPT(CURLOPT_ACCEPT_ENCODING, "");
#undef HTTP_SETOPT
	multi_rc = curl_multi_add_handle(impl->multi, handle->easy);
	if (multi_rc != CURLM_OK) {
		tau_err_set(err, TAU_ERR_STATE, "http", "failed to start request: %s",
					curl_multi_strerror(multi_rc));
		http_release(handle);
		return NULL;
	}
	handle->next = impl->active;
	if (impl->active != NULL) {
		impl->active->prev = handle;
	}
	impl->active = handle;
	return handle;

fail:
	tau_err_set(err, TAU_ERR_STATE, "http", "failed to configure request: %s", curl_easy_strerror(rc));
	http_release(handle);
	return NULL;
}

void tau_http_cancel(tau_http_handle *handle) {
	tau_http_impl *impl;

	if (handle == NULL || handle->done) {
		return;
	}
	handle->canceled = true;
	if (handle->in_callback) {
		return;
	}
	handle->done = true;
	impl = handle->client != NULL ? client_impl(handle->client) : NULL;
	if (impl != NULL) {
		http_unlink(impl, handle);
		if (handle->easy != NULL) {
			(void)curl_multi_remove_handle(impl->multi, handle->easy);
		}
	}
}

void tau_http_handle_free(tau_http_handle *handle) {
	if (handle == NULL) {
		return;
	}
	if (!handle->done) {
		tau_http_cancel(handle);
	}
	http_release(handle);
}
