#include <tau/tau.h>

#include "support/test_fixture.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
	QUEUE_NONE = 0,
	QUEUE_STEER,
	QUEUE_FOLLOW_UP
};

typedef struct {
	int agent_start;
	int agent_end;
	int message_end;
	int message_update;
	bool bad_event;
	tau_client *client;
	int queue_mode;
	bool queued;
	bool queue_failed;
	tau_error error;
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
	if (strcmp(event->type, "message_update") == 0) {
		state->message_update++;
	}
	if (strcmp(event->type, "message_end") == 0) {
		state->message_end++;
		if (strstr(event->json, "\"type\":\"message_end\"") == NULL) {
			state->bad_event = true;
		}
		if (!state->queued && state->client != NULL &&
			strstr(event->json, "\"role\":\"assistant\"") != NULL) {
			tau_status status = TAU_STATUS_OK;

			state->queued = true;
			if (state->queue_mode == QUEUE_STEER) {
				status = tau_client_steer(state->client, "steered text", &state->error);
			} else if (state->queue_mode == QUEUE_FOLLOW_UP) {
				status = tau_client_follow_up(state->client, "follow-up text",
											  &state->error);
			}
			if (status != TAU_STATUS_OK) {
				state->queue_failed = true;
			}
		}
	}
}

static void check_message(tau_client *client, size_t index, tau_client_role role,
						  const char *text) {
	tau_client_message message;
	tau_error error;

	TAU_CHECK_INT_EQ(tau_client_message_at(client, index, &message, &error),
					 TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(message.role, role);
	TAU_CHECK_STR_EQ(message.text, text);
	TAU_CHECK_INT_EQ(message.text_len, strlen(text));
	TAU_CHECK(message.content_count >= 1);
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
	events.client = client;
	events.queue_mode = QUEUE_STEER;
	TAU_CHECK_STR_EQ(tau_client_last_text(client), "");
	TAU_CHECK(tau_client_session_id(client) != NULL);
	TAU_CHECK(tau_client_session_path(client) == NULL);
	TAU_CHECK_INT_EQ(tau_client_prompt(client, "hello", &error), TAU_STATUS_OK);
	TAU_CHECK_STR_EQ(tau_client_last_text(client), "embedded response");
	TAU_CHECK_INT_EQ(tau_client_message_count(client), 4);
	TAU_CHECK(events.queued);
	TAU_CHECK(!events.queue_failed);
	TAU_CHECK(events.agent_start == 1);
	TAU_CHECK(events.agent_end == 1);
	TAU_CHECK(events.message_end >= 4);
	TAU_CHECK(!events.bad_event);
	check_message(client, 0, TAU_CLIENT_ROLE_USER, "hello");
	check_message(client, 1, TAU_CLIENT_ROLE_ASSISTANT, "embedded response");
	check_message(client, 2, TAU_CLIENT_ROLE_USER, "steered text");
	check_message(client, 3, TAU_CLIENT_ROLE_ASSISTANT, "embedded response");
	TAU_CHECK_INT_EQ(tau_client_message_at(client, 99, &(tau_client_message){0}, &error),
					 TAU_STATUS_INVALID);
	TAU_CHECK_INT_EQ(tau_client_prompt(client, "again", &error), TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(tau_client_message_count(client), 6);
	check_message(client, 4, TAU_CLIENT_ROLE_USER, "again");
	check_message(client, 5, TAU_CLIENT_ROLE_ASSISTANT, "embedded response");
	TAU_CHECK(events.agent_start == 2);
	TAU_CHECK(events.agent_end == 2);
	tau_client_free(client);
}

static void test_follow_up_and_clear(const char *dir) {
	tau_client_config config;
	tau_client *client;
	tau_error error;
	event_state events;

	memset(&config, 0, sizeof(config));
	memset(&events, 0, sizeof(events));
	config.model = "faux/faux";
	config.cwd = dir;
	config.faux_text = "follow-up response";
	config.on_event = on_event;
	config.event_ctx = &events;
	client = tau_client_new(&config, &error);
	TAU_CHECK(client != NULL);
	if (client == NULL) {
		fprintf(stderr, "test_embedded: follow-up new failed: %s\n", error.message);
		return;
	}
	events.client = client;
	events.queue_mode = QUEUE_FOLLOW_UP;
	TAU_CHECK_INT_EQ(tau_client_prompt(client, "hello", &error), TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(tau_client_message_count(client), 4);
	TAU_CHECK(events.queued);
	TAU_CHECK(!events.queue_failed);
	check_message(client, 2, TAU_CLIENT_ROLE_USER, "follow-up text");
	check_message(client, 3, TAU_CLIENT_ROLE_ASSISTANT, "follow-up response");

	TAU_CHECK_INT_EQ(tau_client_follow_up(client, "discarded", &error), TAU_STATUS_OK);
	tau_client_clear_queues(client);
	TAU_CHECK_INT_EQ(tau_client_prompt(client, "again", &error), TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(tau_client_message_count(client), 6);
	check_message(client, 4, TAU_CLIENT_ROLE_USER, "again");
	check_message(client, 5, TAU_CLIENT_ROLE_ASSISTANT, "follow-up response");
	TAU_CHECK_INT_EQ(tau_client_steer(NULL, "text", &error), TAU_STATUS_INVALID);
	TAU_CHECK_INT_EQ(tau_client_follow_up(NULL, "text", &error), TAU_STATUS_INVALID);
	TAU_CHECK_INT_EQ(tau_client_steer(client, NULL, &error), TAU_STATUS_INVALID);
	TAU_CHECK_INT_EQ(tau_client_follow_up(client, NULL, &error), TAU_STATUS_INVALID);
	tau_client_clear_queues(NULL);
	TAU_CHECK_INT_EQ(tau_client_message_at(NULL, 0, &(tau_client_message){0}, &error),
					 TAU_STATUS_INVALID);
	TAU_CHECK_INT_EQ(tau_client_message_at(client, 0, NULL, &error), TAU_STATUS_INVALID);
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

static bool find_user_message(tau_client *client, const char *needle, size_t *index) {
	size_t count = tau_client_message_count(client);
	size_t i;

	for (i = 0; i < count; i++) {
		tau_client_message message;
		tau_error error;

		if (tau_client_message_at(client, i, &message, &error) != TAU_STATUS_OK) {
			return false;
		}
		if (message.role == TAU_CLIENT_ROLE_USER && message.text != NULL &&
			strstr(message.text, needle) != NULL) {
			*index = i;
			return true;
		}
	}
	return false;
}

static void test_images(const char *dir) {
	tau_client_config config;
	tau_client *client;
	tau_client_image image;
	tau_client_image_view view;
	tau_client_message message;
	tau_error error;
	tau_err fixture_err;
	char *png = NULL;
	char *wide = NULL;
	char *webp = NULL;
	size_t png_len = 0;
	size_t wide_len = 0;
	size_t webp_len = 0;
	size_t index = 0;

	tau_err_clear(&fixture_err);
	TAU_CHECK_INT_EQ(tau_test_fixture_load("images/1x1.png", &png, &png_len, &fixture_err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_test_fixture_load("images/wide.png", &wide, &wide_len, &fixture_err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_test_fixture_load("images/wide.webp", &webp, &webp_len, &fixture_err),
					 TAU_OK);
	memset(&config, 0, sizeof(config));
	config.model = "faux/faux";
	config.cwd = dir;
	config.faux_text = "image response";
	client = tau_client_new(&config, &error);
	TAU_CHECK(client != NULL);
	if (client == NULL) {
		free(png);
		free(wide);
		free(webp);
		return;
	}

	image.mime_type = "image/png";
	image.data = png;
	image.data_len = png_len;
	TAU_CHECK_INT_EQ(tau_client_prompt_images(client, "with image", &image, 1, &error),
					 TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(tau_client_message_count(client), 2);
	TAU_CHECK_INT_EQ(tau_client_message_at(client, 0, &message, &error), TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(message.role, TAU_CLIENT_ROLE_USER);
	TAU_CHECK_STR_EQ(message.text, "with image");
	TAU_CHECK_INT_EQ(message.image_count, 1);
	TAU_CHECK_INT_EQ(tau_client_message_image_at(client, 0, 0, &view, &error), TAU_STATUS_OK);
	TAU_CHECK_STR_EQ(view.mime_type, "image/png");
	TAU_CHECK_INT_EQ(view.data_len, png_len);
	TAU_CHECK_MEM_EQ(view.data, png, png_len);
	TAU_CHECK_INT_EQ(tau_client_message_image_at(client, 0, 1, &view, &error),
					 TAU_STATUS_INVALID);

	TAU_CHECK_INT_EQ(tau_client_prompt_images(client, NULL, &image, 1, &error), TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(tau_client_message_count(client), 4);
	TAU_CHECK_INT_EQ(tau_client_message_at(client, 2, &message, &error), TAU_STATUS_OK);
	TAU_CHECK_STR_EQ(message.text, "");
	TAU_CHECK_INT_EQ(message.image_count, 1);

	image.data = wide;
	image.data_len = wide_len;
	TAU_CHECK_INT_EQ(tau_client_prompt_images(client, "wide image", &image, 1, &error),
					 TAU_STATUS_OK);
	TAU_CHECK(find_user_message(client, "wide image", &index));
	TAU_CHECK_INT_EQ(tau_client_message_at(client, index, &message, &error), TAU_STATUS_OK);
	TAU_CHECK(strstr(message.text, "original 2001x1, displayed at 2000x1") != NULL);
	TAU_CHECK_INT_EQ(message.image_count, 1);
	TAU_CHECK_INT_EQ(tau_client_message_image_at(client, index, 0, &view, &error),
					 TAU_STATUS_OK);
	TAU_CHECK_STR_EQ(view.mime_type, "image/png");
	TAU_CHECK(view.data_len >= 8);
	TAU_CHECK_MEM_EQ(view.data, "\x89PNG\r\n\x1a\n", 8);

	image.mime_type = "image/webp";
	image.data = webp;
	image.data_len = webp_len;
	TAU_CHECK_INT_EQ(tau_client_prompt_images(client, "wide webp", &image, 1, &error),
					 TAU_STATUS_OK);
	TAU_CHECK(find_user_message(client, "wide webp", &index));
	TAU_CHECK_INT_EQ(tau_client_message_at(client, index, &message, &error), TAU_STATUS_OK);
	TAU_CHECK(strstr(message.text, "[Image omitted:") != NULL);
	TAU_CHECK(strstr(message.text, "cannot be resized") != NULL);
	TAU_CHECK_INT_EQ(message.image_count, 0);

	image.mime_type = "image/png";
	image.data = png;
	image.data_len = png_len;
	TAU_CHECK_INT_EQ(tau_client_steer_images(client, "steer image", &image, 1, &error),
					 TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(tau_client_prompt(client, "consume steer", &error), TAU_STATUS_OK);
	TAU_CHECK(find_user_message(client, "steer image", &index));
	TAU_CHECK_INT_EQ(tau_client_message_at(client, index, &message, &error), TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(message.image_count, 1);
	TAU_CHECK_INT_EQ(tau_client_message_image_at(client, index, 0, &view, &error),
					 TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(view.data_len, png_len);
	TAU_CHECK_MEM_EQ(view.data, png, png_len);

	TAU_CHECK_INT_EQ(tau_client_follow_up_images(client, "follow image", &image, 1, &error),
					 TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(tau_client_prompt(client, "consume follow", &error), TAU_STATUS_OK);
	TAU_CHECK(find_user_message(client, "follow image", &index));
	TAU_CHECK_INT_EQ(tau_client_message_at(client, index, &message, &error), TAU_STATUS_OK);
	TAU_CHECK_INT_EQ(message.image_count, 1);

	TAU_CHECK_INT_EQ(tau_client_prompt_images(client, "bad", NULL, 1, &error),
					 TAU_STATUS_INVALID);
	TAU_CHECK_INT_EQ(tau_client_prompt_images(client, NULL, NULL, 0, &error),
					 TAU_STATUS_INVALID);
	TAU_CHECK_INT_EQ(tau_client_steer_images(client, NULL, NULL, 0, &error),
					 TAU_STATUS_INVALID);
	TAU_CHECK_INT_EQ(tau_client_message_image_at(client, 0, 99, &view, &error),
					 TAU_STATUS_INVALID);

	tau_client_free(client);
	free(png);
	free(wide);
	free(webp);
}

typedef struct {
	int calls;
	bool saw_request;
	bool saw_tool_result;
} custom_state;

static int custom_provider_cb(void *userdata, const char *request_json,
							  tau_client_provider_response *response,
							  tau_error *provider_error) {
	custom_state *custom = (custom_state *)userdata;

	(void)provider_error;
	if (request_json == NULL || strstr(request_json, "\"messages\"") == NULL ||
		strstr(request_json, "\"tools\"") == NULL) {
		return 1;
	}
	custom->saw_request = true;
	custom->calls++;
	if (custom->calls == 1) {
		static const tau_client_tool_call call = {
			"call-1", "write", "{\"path\":\"custom.txt\",\"content\":\"custom tool\"}"};

		response->tool_calls = &call;
		response->tool_call_count = 1;
		response->stop_reason = "tool_use";
		return 0;
	}
	custom->saw_tool_result = strstr(request_json, "\"role\":\"toolResult\"") != NULL;
	if (response->emit_text != NULL &&
		(response->emit_text(response->emit_ctx, "custom ", 7, provider_error) != 0 ||
		 response->emit_text(response->emit_ctx, "done", 4, provider_error) != 0)) {
		return 1;
	}
	response->text = "custom done";
	response->stop_reason = "stop";
	response->input_tokens = 7;
	response->output_tokens = 3;
	response->cost_total = 0.25;
	return 0;
}

static int custom_provider_fail_cb(void *userdata, const char *request_json,
								   tau_client_provider_response *response,
								   tau_error *provider_error) {
	(void)userdata;
	(void)request_json;
	(void)response;
	if (provider_error != NULL) {
		provider_error->code = TAU_STATUS_PROVIDER;
		snprintf(provider_error->message, sizeof(provider_error->message), "provider boom");
	}
	return 1;
}

static void test_custom_provider(const char *dir) {
	custom_state state;
	event_state events;
	tau_client_config config;
	tau_client *client;
	tau_error error;

	memset(&state, 0, sizeof(state));
	memset(&events, 0, sizeof(events));
	memset(&config, 0, sizeof(config));
	config.model = "custom/model";
	config.cwd = dir;
	config.tools = "write";
	config.provider_ctx = &state;
	config.provider_fn = custom_provider_cb;
	config.on_event = on_event;
	config.event_ctx = &events;
	client = tau_client_new(&config, &error);
	TAU_CHECK(client != NULL);
	if (client == NULL) {
		fprintf(stderr, "test_embedded: custom provider new failed: %s\n", error.message);
		return;
	}
	TAU_CHECK_INT_EQ(tau_client_prompt(client, "use the tool", &error), TAU_STATUS_OK);
	TAU_CHECK(state.saw_request);
	TAU_CHECK_INT_EQ(state.calls, 2);
	TAU_CHECK(state.saw_tool_result);
	TAU_CHECK(events.message_update >= 2);
	TAU_CHECK(events.message_end >= 4);
	TAU_CHECK(!events.bad_event);
	TAU_CHECK_STR_EQ(tau_client_last_text(client), "custom done");
	TAU_CHECK_INT_EQ(tau_client_message_count(client), 4);
	check_message(client, 0, TAU_CLIENT_ROLE_USER, "use the tool");
	check_message(client, 1, TAU_CLIENT_ROLE_ASSISTANT, "");
	check_message(client, 2, TAU_CLIENT_ROLE_TOOL_RESULT, "Successfully wrote to custom.txt");
	check_message(client, 3, TAU_CLIENT_ROLE_ASSISTANT, "custom done");
	{
		char path[512];
		FILE *file;

		TAU_CHECK(snprintf(path, sizeof(path), "%s/custom.txt", dir) > 0);
		file = fopen(path, "rb");
		TAU_CHECK(file != NULL);
		if (file != NULL) {
			char content[32] = {0};

			TAU_CHECK(fread(content, 1, sizeof(content) - 1, file) != 0);
			TAU_CHECK_STR_EQ(content, "custom tool");
			(void)fclose(file);
		}
	}
	tau_client_free(client);

	memset(&config, 0, sizeof(config));
	config.model = "custom/model";
	config.cwd = dir;
	config.provider_ctx = &state;
	config.provider_fn = custom_provider_fail_cb;
	client = tau_client_new(&config, &error);
	TAU_CHECK(client != NULL);
	if (client != NULL) {
		TAU_CHECK_INT_EQ(tau_client_prompt(client, "fail", &error), TAU_STATUS_PROVIDER);
		TAU_CHECK(strstr(error.message, "provider boom") != NULL);
		tau_client_free(client);
	}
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
	test_follow_up_and_clear(dir);
	test_file_session(dir);
	test_images(dir);
	test_custom_provider(dir);
	test_errors(dir);
	if (snprintf(path, sizeof(path), "%s/session.jsonl", dir) > 0) {
		(void)unlink(path);
	}
	(void)rmdir(dir);
	TAU_TEST_REPORT("test_embedded");
}
