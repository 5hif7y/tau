#include "support/test_server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "platform/time.h"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

struct tau_test_server {
	int listen_fd;
	uint16_t port;
	pthread_t thread;
	bool thread_started;
	pthread_mutex_t lock;
	bool stop;
	unsigned requests;
	char method[16];
	char path[256];
	char *body;
	size_t body_len;
	char *request_headers;
	tau_test_response *responses;
	size_t response_count;
};

static const char *status_reason(int status) {
	switch (status) {
	case 200:
		return "OK";
	case 201:
		return "Created";
	case 204:
		return "No Content";
	case 400:
		return "Bad Request";
	case 408:
		return "Request Timeout";
	case 409:
		return "Conflict";
	case 429:
		return "Too Many Requests";
	case 404:
		return "Not Found";
	case 500:
		return "Internal Server Error";
	case 502:
		return "Bad Gateway";
	case 503:
		return "Service Unavailable";
	case 504:
		return "Gateway Timeout";
	case 520:
		return "Web Server Returned an Unknown Error";
	case 524:
		return "A Timeout Occurred";
	default:
		return "OK";
	}
}

static bool send_all(int fd, const void *data, size_t len) {
	const char *bytes = (const char *)data;

	while (len != 0) {
		ssize_t sent = send(fd, bytes, len, MSG_NOSIGNAL);

		if (sent < 0) {
			if (errno == EINTR) {
				continue;
			}
			return false;
		}
		if (sent == 0) {
			return false;
		}
		bytes += (size_t)sent;
		len -= (size_t)sent;
	}
	return true;
}

static size_t parse_content_length(const char *buffer, const char *header_end) {
	const char *line = strstr(buffer, "\r\n");

	if (line == NULL) {
		return 0;
	}
	line += 2;
	while (line < header_end) {
		const char *next = strstr(line, "\r\n");
		size_t len;

		if (next == NULL) {
			break;
		}
		len = (size_t)(next - line);
		if (len >= 15 && strncasecmp(line, "Content-Length:", 15) == 0) {
			return (size_t)strtoul(line + 15, NULL, 10);
		}
		line = next + 2;
	}
	return 0;
}

static void store_request(tau_test_server *server, const char *method, const char *path,
						  char *body, size_t body_len, const char *headers, size_t headers_len) {
	char *headers_copy = (char *)malloc(headers_len + 1);

	if (headers_copy != NULL) {
		memcpy(headers_copy, headers, headers_len);
		headers_copy[headers_len] = '\0';
	}
	(void)pthread_mutex_lock(&server->lock);
	(void)snprintf(server->method, sizeof(server->method), "%s", method);
	(void)snprintf(server->path, sizeof(server->path), "%s", path);
	free(server->body);
	free(server->request_headers);
	server->body = body;
	server->body_len = body_len;
	server->request_headers = headers_copy;
	server->requests++;
	(void)pthread_mutex_unlock(&server->lock);
}

static tau_test_response next_response(tau_test_server *server) {
	unsigned index;
	tau_test_response response;

	(void)pthread_mutex_lock(&server->lock);
	index = server->requests;
	if (index >= server->response_count) {
		index = (unsigned)(server->response_count - 1);
	}
	response = server->responses[index];
	(void)pthread_mutex_unlock(&server->lock);
	return response;
}

static void handle_connection(tau_test_server *server, int fd) {
	char buffer[16384];
	size_t used = 0;
	char *header_end = NULL;
	size_t body_offset;
	size_t content_length;
	size_t have;
	size_t body_len;
	char *body = NULL;
	char method[16] = "";
	char path[256] = "";
	char header[512];
	int header_len;
	size_t offset;
	size_t chunk_size;
	tau_test_response response;

	while (used < sizeof(buffer) - 1) {
		ssize_t received = recv(fd, buffer + used, sizeof(buffer) - 1 - used, 0);

		if (received <= 0) {
			return;
		}
		used += (size_t)received;
		buffer[used] = '\0';
		header_end = strstr(buffer, "\r\n\r\n");
		if (header_end != NULL) {
			break;
		}
	}
	if (header_end == NULL) {
		return;
	}
	(void)sscanf(buffer, "%15s %255s", method, path);
	content_length = parse_content_length(buffer, header_end);
	if (content_length > (1u << 20)) {
		return;
	}
	body_offset = (size_t)(header_end - buffer) + 4;
	have = used > body_offset ? used - body_offset : 0;
	if (have > content_length) {
		have = content_length;
	}
	body_len = content_length;
	body = (char *)malloc(body_len + 1);
	if (body == NULL) {
		return;
	}
	if (have != 0) {
		memcpy(body, buffer + body_offset, have);
	}
	while (have < body_len) {
		ssize_t received = recv(fd, body + have, body_len - have, 0);

		if (received <= 0) {
			free(body);
			return;
		}
		have += (size_t)received;
	}
	body[body_len] = '\0';
	response = next_response(server);
	store_request(server, method, path, body, body_len, buffer, body_offset);
	if (response.no_response) {
		return;
	}
	if (response.delay_ms != 0) {
		tau_sleep_ms(response.delay_ms);
	}
	header_len = snprintf(header, sizeof(header),
						  "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nConnection: close\r\n",
						  response.status, status_reason(response.status),
						  response.content_type != NULL ? response.content_type : "text/plain");
	if (header_len < 0 || (size_t)header_len >= sizeof(header)) {
		return;
	}
	if (response.headers != NULL) {
		int extra = snprintf(header + header_len, sizeof(header) - (size_t)header_len, "%s",
							 response.headers);
		if (extra < 0 || (size_t)extra >= sizeof(header) - (size_t)header_len) {
			return;
		}
		header_len += extra;
	}
	if (response.chunked) {
		int extra = snprintf(header + header_len, sizeof(header) - (size_t)header_len,
							 "Transfer-Encoding: chunked\r\n\r\n");
		if (extra < 0 || (size_t)extra >= sizeof(header) - (size_t)header_len) {
			return;
		}
		header_len += extra;
	} else {
		int extra = snprintf(header + header_len, sizeof(header) - (size_t)header_len,
							 "Content-Length: %zu\r\n\r\n", response.body_len);
		if (extra < 0 || (size_t)extra >= sizeof(header) - (size_t)header_len) {
			return;
		}
		header_len += extra;
	}
	if (!send_all(fd, header, (size_t)header_len)) {
		return;
	}
	if (!response.chunked) {
		if (response.body_len != 0) {
			(void)send_all(fd, response.body, response.body_len);
		}
		return;
	}
	chunk_size = response.chunk_size != 0 ? response.chunk_size : 4;
	for (offset = 0; offset < response.body_len; offset += chunk_size) {
		char chunk_header[32];
		size_t remaining = response.body_len - offset;
		size_t size = remaining < chunk_size ? remaining : chunk_size;
		int chunk_len = snprintf(chunk_header, sizeof(chunk_header), "%zx\r\n", size);

		if (chunk_len < 0 || (size_t)chunk_len >= sizeof(chunk_header)) {
			return;
		}
		if (!send_all(fd, chunk_header, (size_t)chunk_len) ||
			!send_all(fd, response.body + offset, size) ||
			!send_all(fd, "\r\n", 2)) {
			return;
		}
		if (response.chunk_delay_ms != 0) {
			tau_sleep_ms(response.chunk_delay_ms);
		}
	}
	(void)send_all(fd, "0\r\n\r\n", 5);
}

static void *server_thread(void *arg) {
	tau_test_server *server = (tau_test_server *)arg;

	for (;;) {
		struct pollfd pollfd;
		int stop;
		int ready;
		int conn;
		struct timeval timeout;

		(void)pthread_mutex_lock(&server->lock);
		stop = server->stop;
		(void)pthread_mutex_unlock(&server->lock);
		if (stop) {
			break;
		}
		pollfd.fd = server->listen_fd;
		pollfd.events = POLLIN;
		pollfd.revents = 0;
		ready = poll(&pollfd, 1, 100);
		if (ready <= 0) {
			continue;
		}
		conn = accept(server->listen_fd, NULL, NULL);
		if (conn < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}
		timeout.tv_sec = 1;
		timeout.tv_usec = 0;
		(void)setsockopt(conn, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
		handle_connection(server, conn);
		(void)close(conn);
	}
	return NULL;
}

int tau_test_server_start_sequence(tau_test_server **out, const tau_test_response *responses,
								   size_t response_count, tau_err *err) {
	tau_test_server *server;
	struct sockaddr_in address;
	socklen_t address_len;
	int fd;

	if (out == NULL || responses == NULL || response_count == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "test-server", "invalid parameters");
		return TAU_ERR_INVALID;
	}
	*out = NULL;
	(void)signal(SIGPIPE, SIG_IGN);
	server = (tau_test_server *)calloc(1, sizeof(*server));
	if (server == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "test-server", "out of memory");
		return TAU_ERR_NOMEM;
	}
	server->responses = (tau_test_response *)malloc(response_count * sizeof(*responses));
	if (server->responses == NULL) {
		free(server);
		tau_err_set(err, TAU_ERR_NOMEM, "test-server", "out of memory");
		return TAU_ERR_NOMEM;
	}
	memcpy(server->responses, responses, response_count * sizeof(*responses));
	server->response_count = response_count;
	server->listen_fd = -1;
	if (pthread_mutex_init(&server->lock, NULL) != 0) {
		free(server->responses);
		free(server);
		tau_err_set(err, TAU_ERR_STATE, "test-server", "failed to initialize mutex");
		return TAU_ERR_STATE;
	}
	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		tau_err_set_errno(err, "test-server", "socket");
		pthread_mutex_destroy(&server->lock);
		free(server->responses);
		free(server);
		return TAU_ERR_IO;
	}
	{
		int reuse = 1;
		(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
	}
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = 0;
	if (bind(fd, (struct sockaddr *)&address, sizeof(address)) != 0 ||
		listen(fd, 8) != 0) {
		tau_err_set_errno(err, "test-server", "bind/listen");
		(void)close(fd);
		pthread_mutex_destroy(&server->lock);
		free(server->responses);
		free(server);
		return TAU_ERR_IO;
	}
	address_len = sizeof(address);
	if (getsockname(fd, (struct sockaddr *)&address, &address_len) != 0) {
		tau_err_set_errno(err, "test-server", "getsockname");
		(void)close(fd);
		pthread_mutex_destroy(&server->lock);
		free(server->responses);
		free(server);
		return TAU_ERR_IO;
	}
	server->listen_fd = fd;
	server->port = ntohs(address.sin_port);
	if (pthread_create(&server->thread, NULL, server_thread, server) != 0) {
		tau_err_set(err, TAU_ERR_STATE, "test-server", "failed to start thread");
		(void)close(fd);
		pthread_mutex_destroy(&server->lock);
		free(server->responses);
		free(server);
		return TAU_ERR_STATE;
	}
	server->thread_started = true;
	*out = server;
	return TAU_OK;
}

int tau_test_server_start(tau_test_server **out, const tau_test_response *response, tau_err *err) {
	return tau_test_server_start_sequence(out, response, 1, err);
}

uint16_t tau_test_server_port(const tau_test_server *server) {
	return server != NULL ? server->port : 0;
}

unsigned tau_test_server_request_count(const tau_test_server *server) {
	return server != NULL ? server->requests : 0;
}

const char *tau_test_server_last_method(const tau_test_server *server) {
	return server != NULL ? server->method : "";
}

const char *tau_test_server_last_path(const tau_test_server *server) {
	return server != NULL ? server->path : "";
}

const char *tau_test_server_last_body(const tau_test_server *server) {
	return server != NULL && server->body != NULL ? server->body : "";
}

size_t tau_test_server_last_body_len(const tau_test_server *server) {
	return server != NULL ? server->body_len : 0;
}

const char *tau_test_server_last_headers(const tau_test_server *server) {
	return server != NULL && server->request_headers != NULL ? server->request_headers : "";
}

void tau_test_server_stop(tau_test_server *server) {
	if (server == NULL) {
		return;
	}
	(void)pthread_mutex_lock(&server->lock);
	server->stop = true;
	(void)pthread_mutex_unlock(&server->lock);
	if (server->thread_started) {
		(void)pthread_join(server->thread, NULL);
		server->thread_started = false;
	}
	if (server->listen_fd >= 0) {
		(void)close(server->listen_fd);
		server->listen_fd = -1;
	}
	free(server->body);
	free(server->request_headers);
	free(server->responses);
	pthread_mutex_destroy(&server->lock);
	free(server);
}
