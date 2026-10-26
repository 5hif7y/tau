#include <tau/tau.h>

#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
	int agent_start;
	int agent_end;
	int message_end;
	bool bad_event;
} event_state;

static void on_event(const tau_client_event *event, void *ctx) {
	event_state *state = (event_state *)ctx;

	if (event == NULL || event->type == NULL || event->json == NULL) {
		state->bad_event = true;
		return;
	}
	if (strcmp(event->type, "agent_start") == 0) {
		state->agent_start++;
	}
	if (strcmp(event->type, "agent_end") == 0) {
		state->agent_end++;
	}
	if (strcmp(event->type, "message_end") == 0) {
		state->message_end++;
		if (strstr(event->json, "\"type\":\"message_end\"") == NULL) {
			state->bad_event = true;
		}
	}
}

static void test_in_memory(const char *dir) {
	tau_client_config config;
	tau_client *client;
	tau_error error;
	event_state events;

	memset(&config, 0, sizeof(config));
	memset(&events, 0, sizeof(events));
	config.model = "faux/faux";
	config.cwd = dir;
	config.faux_text = "embedded response";
	config.on_event = on_event;
	config.event_ctx = &events;
	client = tau_client_new(&config, &error);
	TAU_CHECK(client != NULL);
	if (client == NULL) {
		fprintf(stderr, "test_embedded: new failed: %s\n", error.message);
		return;
	}
	TAU_CHECK_STR_EQ(tau_client_last_text(client), "");
	TAU_CHECK(tau_client_session_id(client) != NULL);
	TAU_CHECK(tau_client_session_path(client) == NULL);
	TAU_CHECK_INT_EQ(tau_client_prompt(client, "hello", &error), TAU_STATUS_OK);
	TAU_CHECK_STR_EQ(tau_client_last_text(client), "embedded response");
	TAU_CHECK(tau_client_message_count(client) >= 2);
	TAU_CHECK(events.agent_start == 1);
	TAU_CHECK(events.agent_end == 1);
	TAU_CHECK(events.message_end >= 2);
	TAU_CHECK(!events.bad_event);
	TAU_CHECK_INT_EQ(tau_client_prompt(client, "again", &error), TAU_STATUS_OK);
	TAU_CHECK(tau_client_message_count(client) >= 4);
	TAU_CHECK(events.agent_start == 2);
	TAU_CHECK(events.agent_end == 2);
	tau_client_free(client);
}

static void test_file_session(const char *dir) {
	char path[512];
	tau_client_config config;
	tau_client *client;
	tau_error error;
	int rc;

	rc = snprintf(path, sizeof(path), "%s/session.jsonl", dir);
	TAU_CHECK(rc > 0 && (size_t)rc < sizeof(path));
	memset(&config, 0, sizeof(config));
	config.model = "faux/faux";
	config.cwd = dir;
	config.session_path = path;
	config.faux_text = "stored response";
	client = tau_client_new(&config, &error);
	TAU_CHECK(client != NULL);
	if (client == NULL) {
		fprintf(stderr, "test_embedded: file session new failed: %s\n", error.message);
		return;
	}
	TAU_CHECK_STR_EQ(tau_client_session_path(client), path);
	TAU_CHECK_INT_EQ(tau_client_prompt(client, "persist me", &error), TAU_STATUS_OK);
	TAU_CHECK_STR_EQ(tau_client_last_text(client), "stored response");
	TAU_CHECK(access(path, F_OK) == 0);
	tau_client_free(client);

	memset(&config, 0, sizeof(config));
	config.model = "faux/faux";
	config.cwd = dir;
	config.session_path = path;
	config.faux_text = "loaded response";
	client = tau_client_new(&config, &error);
	TAU_CHECK(client != NULL);
	if (client == NULL) {
		fprintf(stderr, "test_embedded: reopen failed: %s\n", error.message);
		return;
	}
	TAU_CHECK(tau_client_message_count(client) >= 2);
	TAU_CHECK_INT_EQ(tau_client_prompt(client, "continue", &error), TAU_STATUS_OK);
	TAU_CHECK_STR_EQ(tau_client_last_text(client), "loaded response");
	TAU_CHECK(tau_client_message_count(client) >= 4);
	tau_client_free(client);
}

static void test_errors(const char *dir) {
	tau_client_config config;
	tau_client *client;
	tau_error error;

	memset(&config, 0, sizeof(config));
	config.cwd = dir;
	client = tau_client_new(&config, &error);
	TAU_CHECK(client == NULL);
	TAU_CHECK_INT_EQ(error.code, TAU_STATUS_INVALID);

	memset(&config, 0, sizeof(config));
	config.model = "unknown/model";
	config.cwd = dir;
	client = tau_client_new(&config, &error);
	TAU_CHECK(client == NULL);
	TAU_CHECK_INT_EQ(error.code, TAU_STATUS_INVALID);

	TAU_CHECK_INT_EQ(tau_client_prompt(NULL, "hello", &error), TAU_STATUS_INVALID);
	TAU_CHECK_INT_EQ(error.code, TAU_STATUS_INVALID);
	tau_client_free(NULL);
}

int main(void) {
	char dir[] = "/tmp/tau-embedded-XXXXXX";
	char path[512];

	if (mkdtemp(dir) == NULL) {
		fprintf(stderr, "test_embedded: mkdtemp failed\n");
		return 1;
	}
	test_in_memory(dir);
	test_file_session(dir);
	test_errors(dir);
	if (snprintf(path, sizeof(path), "%s/session.jsonl", dir) > 0) {
		(void)unlink(path);
	}
	(void)rmdir(dir);
	TAU_TEST_REPORT("test_embedded");
}
