#ifndef TAU_TEST_SERVER_H
#define TAU_TEST_SERVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

typedef struct tau_test_server tau_test_server;

typedef struct {
	int status;
	const char *content_type;
	const char *body;
	size_t body_len;
	const char *headers;
	bool chunked;
	size_t chunk_size;
	unsigned delay_ms;
	unsigned chunk_delay_ms;
	bool no_response;
} tau_test_response;

int tau_test_server_start(tau_test_server **out, const tau_test_response *response, tau_err *err);
/*
 * Serves `responses[0]`, `responses[1]`, ... in request order. The last
 * response is reused after the sequence is exhausted. The array is copied, but
 * the response bodies and header strings remain caller-owned.
 */
int tau_test_server_start_sequence(tau_test_server **out, const tau_test_response *responses,
								   size_t response_count, tau_err *err);
uint16_t tau_test_server_port(const tau_test_server *server);
unsigned tau_test_server_request_count(const tau_test_server *server);
const char *tau_test_server_last_method(const tau_test_server *server);
const char *tau_test_server_last_path(const tau_test_server *server);
const char *tau_test_server_last_body(const tau_test_server *server);
const char *tau_test_server_last_headers(const tau_test_server *server);
size_t tau_test_server_last_body_len(const tau_test_server *server);
void tau_test_server_stop(tau_test_server *server);

#endif
