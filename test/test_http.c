#include "core/http.h"
#include "core/sched.h"
#include "core/str.h"
#include "platform/time.h"
#include "support/test_server.h"
#include "test.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct {
	tau_sched *sched;
	tau_http_handle *handle;
	long status;
	bool completed;
	tau_err_code code;
	char error[512];
	tau_str body;
	tau_str headers;
	unsigned body_chunks;
	bool cancel_on_first_body;
	bool cancel_requested;
	int cancel_count;
} http_ctx;

static void ctx_init(http_ctx *ctx, tau_sched *sched) {
	memset(ctx, 0, sizeof(*ctx));
	ctx->sched = sched;
	ctx->code = TAU_OK;
	tau_str_init(&ctx->body);
	tau_str_init(&ctx->headers);
}

static void ctx_free(http_ctx *ctx) {
	tau_str_free(&ctx->body);
	tau_str_free(&ctx->headers);
}

static void on_headers(const char *data, size_t len, void *userdata) {
	http_ctx *ctx = (http_ctx *)userdata;

	(void)tau_str_append(&ctx->headers, data, len, NULL);
}

static void on_body(const char *data, size_t len, void *userdata) {
	http_ctx *ctx = (http_ctx *)userdata;

	ctx->body_chunks++;
	(void)tau_str_append(&ctx->body, data, len, NULL);
	if (ctx->cancel_on_first_body && ctx->body_chunks == 1 && !ctx->cancel_requested) {
		ctx->cancel_requested = true;
		tau_http_cancel(ctx->handle);
		ctx->cancel_count++;
		tau_sched_stop(ctx->sched);
	}
}

static void on_complete(long status, const tau_err *err, void *userdata) {
	http_ctx *ctx = (http_ctx *)userdata;

	ctx->completed = true;
	ctx->status = status;
	ctx->code = err != NULL ? err->code : TAU_OK;
	if (err != NULL) {
		(void)snprintf(ctx->error, sizeof(ctx->error), "%s", err->message);
	}
	tau_sched_stop(ctx->sched);
}

static const tau_http_callbacks callbacks = {on_headers, on_body, on_complete};

static void make_url(char *buffer, size_t size, uint16_t port, const char *path) {
	(void)snprintf(buffer, size, "http://127.0.0.1:%u%s", (unsigned)port, path);
}

static void test_get(void) {
	tau_sched sched;
	tau_http_client client;
	tau_test_server *server = NULL;
	http_ctx ctx;
	tau_http_request request;
	tau_http_handle *handle;
	tau_err err;
	tau_test_response response;
	char url[256];

	memset(&request, 0, sizeof(request));
	memset(&response, 0, sizeof(response));
	response.status = 200;
	response.content_type = "text/plain";
	response.body = "hello";
	response.body_len = 5;
	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_http_init(&client, &sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(url, sizeof(url), tau_test_server_port(server), "/hello");
	ctx_init(&ctx, &sched);
	request.method = "GET";
	request.url = url;
	request.connect_timeout_ms = 2000;
	request.total_timeout_ms = 5000;
	handle = tau_http_start(&client, &request, &callbacks, &ctx, &err);
	TAU_CHECK(handle != NULL);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	TAU_CHECK(ctx.completed);
	TAU_CHECK_INT_EQ(ctx.status, 200);
	TAU_CHECK_INT_EQ(ctx.code, TAU_OK);
	TAU_CHECK_STR_EQ(ctx.body.data, "hello");
	TAU_CHECK(strstr(ctx.headers.data, "HTTP/1.1 200") != NULL);
	TAU_CHECK(strstr(ctx.headers.data, "text/plain") != NULL);
	TAU_CHECK_INT_EQ(tau_test_server_request_count(server), 1);
	TAU_CHECK_STR_EQ(tau_test_server_last_method(server), "GET");
	tau_http_handle_free(handle);
	ctx_free(&ctx);
	tau_test_server_stop(server);
	tau_http_free(&client);
	tau_sched_free(&sched);
}

static void test_post(void) {
	tau_sched sched;
	tau_http_client client;
	tau_test_server *server = NULL;
	http_ctx ctx;
	tau_http_request request;
	tau_http_handle *handle;
	tau_err err;
	tau_test_response response;
	const char *headers[] = {"Content-Type: text/plain", NULL};
	char url[256];

	memset(&request, 0, sizeof(request));
	memset(&response, 0, sizeof(response));
	response.status = 200;
	response.body = "ok";
	response.body_len = 2;
	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_http_init(&client, &sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(url, sizeof(url), tau_test_server_port(server), "/echo");
	ctx_init(&ctx, &sched);
	request.method = "POST";
	request.url = url;
	request.headers = headers;
	request.body = "ping";
	request.body_len = 4;
	request.total_timeout_ms = 5000;
	handle = tau_http_start(&client, &request, &callbacks, &ctx, &err);
	TAU_CHECK(handle != NULL);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	TAU_CHECK(ctx.completed);
	TAU_CHECK_INT_EQ(ctx.code, TAU_OK);
	TAU_CHECK_INT_EQ(ctx.status, 200);
	TAU_CHECK_STR_EQ(tau_test_server_last_method(server), "POST");
	TAU_CHECK_STR_EQ(tau_test_server_last_path(server), "/echo");
	TAU_CHECK_INT_EQ(tau_test_server_last_body_len(server), 4);
	TAU_CHECK_STR_EQ(tau_test_server_last_body(server), "ping");
	tau_http_handle_free(handle);
	ctx_free(&ctx);
	tau_test_server_stop(server);
	tau_http_free(&client);
	tau_sched_free(&sched);
}

static void test_chunked(void) {
	tau_sched sched;
	tau_http_client client;
	tau_test_server *server = NULL;
	http_ctx ctx;
	tau_http_request request;
	tau_http_handle *handle;
	tau_err err;
	tau_test_response response;
	char url[256];

	memset(&request, 0, sizeof(request));
	memset(&response, 0, sizeof(response));
	response.status = 200;
	response.body = "abcdef";
	response.body_len = 6;
	response.chunked = true;
	response.chunk_size = 2;
	response.chunk_delay_ms = 1;
	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_http_init(&client, &sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(url, sizeof(url), tau_test_server_port(server), "/chunks");
	ctx_init(&ctx, &sched);
	request.url = url;
	request.total_timeout_ms = 5000;
	handle = tau_http_start(&client, &request, &callbacks, &ctx, &err);
	TAU_CHECK(handle != NULL);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	TAU_CHECK(ctx.completed);
	TAU_CHECK_INT_EQ(ctx.code, TAU_OK);
	TAU_CHECK_STR_EQ(ctx.body.data, "abcdef");
	TAU_CHECK(ctx.body_chunks >= 1);
	tau_http_handle_free(handle);
	ctx_free(&ctx);
	tau_test_server_stop(server);
	tau_http_free(&client);
	tau_sched_free(&sched);
}

static void test_status(void) {
	tau_sched sched;
	tau_http_client client;
	tau_test_server *server = NULL;
	http_ctx ctx;
	tau_http_request request;
	tau_http_handle *handle;
	tau_err err;
	tau_test_response response;
	char url[256];

	memset(&request, 0, sizeof(request));
	memset(&response, 0, sizeof(response));
	response.status = 500;
	response.body = "boom";
	response.body_len = 4;
	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_http_init(&client, &sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(url, sizeof(url), tau_test_server_port(server), "/error");
	ctx_init(&ctx, &sched);
	request.url = url;
	request.total_timeout_ms = 5000;
	handle = tau_http_start(&client, &request, &callbacks, &ctx, &err);
	TAU_CHECK(handle != NULL);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	TAU_CHECK(ctx.completed);
	TAU_CHECK_INT_EQ(ctx.status, 500);
	TAU_CHECK_INT_EQ(ctx.code, TAU_OK);
	TAU_CHECK_STR_EQ(ctx.body.data, "boom");
	tau_http_handle_free(handle);
	ctx_free(&ctx);
	tau_test_server_stop(server);
	tau_http_free(&client);
	tau_sched_free(&sched);
}

static void test_timeout(void) {
	tau_sched sched;
	tau_http_client client;
	tau_test_server *server = NULL;
	http_ctx ctx;
	tau_http_request request;
	tau_http_handle *handle;
	tau_err err;
	tau_test_response response;
	char url[256];

	memset(&request, 0, sizeof(request));
	memset(&response, 0, sizeof(response));
	response.status = 200;
	response.body = "late";
	response.body_len = 4;
	response.delay_ms = 300;
	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_http_init(&client, &sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(url, sizeof(url), tau_test_server_port(server), "/slow");
	ctx_init(&ctx, &sched);
	request.url = url;
	request.total_timeout_ms = 50;
	handle = tau_http_start(&client, &request, &callbacks, &ctx, &err);
	TAU_CHECK(handle != NULL);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	TAU_CHECK(ctx.completed);
	TAU_CHECK_INT_EQ(ctx.code, TAU_ERR_TIMEOUT);
	tau_http_handle_free(handle);
	ctx_free(&ctx);
	tau_test_server_stop(server);
	tau_http_free(&client);
	tau_sched_free(&sched);
}

typedef struct {
	tau_sched *sched;
	tau_http_handle **handle;
	int canceled;
} cancel_ctx;

static void cancel_timer(void *arg) {
	cancel_ctx *ctx = (cancel_ctx *)arg;

	tau_http_cancel(*ctx->handle);
	ctx->canceled++;
	tau_sched_stop(ctx->sched);
}

static void test_cancel(void) {
	tau_sched sched;
	tau_http_client client;
	tau_test_server *server = NULL;
	http_ctx ctx;
	tau_http_request request;
	tau_http_handle *handle;
	tau_err err;
	tau_test_response response;
	cancel_ctx cancel;
	char url[256];

	memset(&request, 0, sizeof(request));
	memset(&response, 0, sizeof(response));
	response.status = 200;
	response.body = "never";
	response.body_len = 5;
	response.delay_ms = 500;
	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_http_init(&client, &sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(url, sizeof(url), tau_test_server_port(server), "/cancel");
	ctx_init(&ctx, &sched);
	request.url = url;
	request.total_timeout_ms = 5000;
	handle = tau_http_start(&client, &request, &callbacks, &ctx, &err);
	TAU_CHECK(handle != NULL);
	cancel.sched = &sched;
	cancel.handle = &handle;
	cancel.canceled = 0;
	TAU_CHECK_INT_EQ(tau_sched_timer(&sched, tau_now_ms() + 20, cancel_timer, &cancel, NULL, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	TAU_CHECK_INT_EQ(cancel.canceled, 1);
	TAU_CHECK(!ctx.completed);
	tau_http_handle_free(handle);
	ctx_free(&ctx);
	tau_test_server_stop(server);
	tau_http_free(&client);
	tau_sched_free(&sched);
}

static void test_cancel_midstream(void) {
	tau_sched sched;
	tau_http_client client;
	tau_test_server *server = NULL;
	http_ctx ctx;
	tau_http_request request;
	tau_http_handle *handle;
	tau_err err;
	tau_test_response response;
	char url[256];

	memset(&request, 0, sizeof(request));
	memset(&response, 0, sizeof(response));
	response.status = 200;
	response.body = "abcdef";
	response.body_len = 6;
	response.chunked = true;
	response.chunk_size = 1;
	response.chunk_delay_ms = 10;
	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_http_init(&client, &sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_test_server_start(&server, &response, &err), TAU_OK);
	make_url(url, sizeof(url), tau_test_server_port(server), "/midstream");
	ctx_init(&ctx, &sched);
	ctx.cancel_on_first_body = true;
	request.url = url;
	request.total_timeout_ms = 5000;
	handle = tau_http_start(&client, &request, &callbacks, &ctx, &err);
	TAU_CHECK(handle != NULL);
	ctx.handle = handle;
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	TAU_CHECK(ctx.body_chunks >= 1);
	TAU_CHECK_INT_EQ(ctx.cancel_count, 1);
	TAU_CHECK(!ctx.completed);
	tau_http_handle_free(handle);
	ctx_free(&ctx);
	tau_test_server_stop(server);
	tau_http_free(&client);
	tau_sched_free(&sched);
}

static uint16_t unused_port(void) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in address;
	socklen_t len = sizeof(address);
	uint16_t port = 0;

	if (fd < 0) {
		return 0;
	}
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = 0;
	if (bind(fd, (struct sockaddr *)&address, sizeof(address)) == 0 &&
		getsockname(fd, (struct sockaddr *)&address, &len) == 0) {
		port = ntohs(address.sin_port);
	}
	(void)close(fd);
	return port;
}

static void test_refused(void) {
	tau_sched sched;
	tau_http_client client;
	http_ctx ctx;
	tau_http_request request;
	tau_http_handle *handle;
	tau_err err;
	char url[256];
	uint16_t port = unused_port();
	char path[32];

	TAU_CHECK(port != 0);
	(void)snprintf(path, sizeof(path), ":%u/refused", (unsigned)port);
	(void)snprintf(url, sizeof(url), "http://127.0.0.1%s", path);
	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_http_init(&client, &sched, &err), TAU_OK);
	ctx_init(&ctx, &sched);
	memset(&request, 0, sizeof(request));
	request.url = url;
	request.total_timeout_ms = 2000;
	handle = tau_http_start(&client, &request, &callbacks, &ctx, &err);
	TAU_CHECK(handle != NULL);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	TAU_CHECK(ctx.completed);
	TAU_CHECK(ctx.code != TAU_OK);
	tau_http_handle_free(handle);
	ctx_free(&ctx);
	tau_http_free(&client);
	tau_sched_free(&sched);
}

int main(void) {
	test_get();
	test_post();
	test_chunked();
	test_status();
	test_timeout();
	test_cancel();
	test_cancel_midstream();
	test_refused();
	TAU_TEST_REPORT("test_http");
}
