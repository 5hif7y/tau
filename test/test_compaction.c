#include "ai/faux.h"
#include "ai/provider.h"
#include "ai/types.h"
#include "coding/compaction.h"
#include "coding/session.h"
#include "coding/settings.h"
#include "core/str.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static void init_text_message(tau_ai_message *message, tau_ai_role role, int64_t timestamp,
							 const char *text) {
	tau_ai_content *content;
	tau_err err;

	tau_ai_message_init(message, role, timestamp);
	content = tau_ai_message_add(message, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, text, strlen(text), &err), TAU_OK);
	}
}

static void append_text(tau_session *session, tau_ai_role role, int64_t timestamp,
					   const char *text, char **out_id) {
	tau_ai_message message;
	tau_err err;

	tau_err_clear(&err);
	init_text_message(&message, role, timestamp, text);
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, out_id, &err), TAU_OK);
	tau_ai_message_free(&message);
}

typedef struct {
	const tau_ai_provider *inner;
	bool saw_custom;
} capture_state;

static int capture_stream(void *state, const tau_ai_request *request, const char *base_url,
						  tau_ai_event_cb on_event, void *ctx, tau_err *err) {
	capture_state *capture = (capture_state *)state;
	size_t i;
	size_t j;

	for (i = 0; i < request->message_len; i++) {
		for (j = 0; j < request->messages[i].content_len; j++) {
			const tau_ai_content *content = &request->messages[i].content[j];

			if (content->type == TAU_AI_CONTENT_TEXT && content->text != NULL &&
				strstr(content->text, "Additional focus: custom focus") != NULL) {
				capture->saw_custom = true;
			}
		}
	}
	return tau_ai_provider_stream(capture->inner, request, base_url, on_event, ctx, err);
}

static void test_estimate_and_threshold(void) {
	tau_ai_message message;
	tau_settings settings;
	tau_err err;

	tau_err_clear(&err);
	init_text_message(&message, TAU_AI_ROLE_USER, 1, "12345678");
	TAU_CHECK_INT_EQ(tau_compaction_estimate_tokens(&message, 1), 2);
	tau_ai_message_free(&message);

	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 2, "123456789");
	TAU_CHECK_INT_EQ(tau_compaction_estimate_tokens(&message, 1), 3);
	tau_ai_message_free(&message);
	TAU_CHECK_INT_EQ(tau_compaction_estimate_tokens(NULL, 0), 0);

	tau_settings_init(&settings);
	settings.compaction_reserve_tokens = 10;
	TAU_CHECK(!tau_compaction_should_compact(90, 100, &settings));
	TAU_CHECK(tau_compaction_should_compact(91, 100, &settings));
	TAU_CHECK(tau_compaction_should_compact(100, 100, &settings));
	TAU_CHECK(!tau_compaction_should_compact(100, 0, &settings));
	settings.compaction_enabled = false;
	TAU_CHECK(!tau_compaction_should_compact(100, 100, &settings));
	tau_settings_free(&settings);
}

static void test_plan_and_apply(void) {
	tau_session *session = NULL;
	tau_ai_message message;
	tau_ai_message *active = NULL;
	size_t active_len = 0;
	tau_compaction_plan plan;
	tau_compaction_plan next;
	tau_ai_faux faux;
	tau_ai_provider provider;
	tau_ai_usage usage;
	tau_str summary;
	tau_err err;
	char *user1 = NULL;
	char *assistant1 = NULL;
	char *user2 = NULL;
	char *assistant2 = NULL;
	char *user3 = NULL;
	char *assistant3 = NULL;

	tau_err_clear(&err);
	tau_ai_faux_init(&faux);
	TAU_CHECK_INT_EQ(tau_ai_faux_set_text(&faux, "summary text", 12, &err), TAU_OK);
	provider = tau_ai_provider_faux(&faux);

	TAU_CHECK_INT_EQ(tau_session_new("/tmp", NULL, &session, &err), TAU_OK);
	init_text_message(&message, TAU_AI_ROLE_USER, 1, "u1");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &user1, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 2, "a1");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &assistant1, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_USER, 3, "u2");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &user2, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 4, "a2");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &assistant2, &err), TAU_OK);
	tau_ai_message_free(&message);

	tau_compaction_plan_init(&plan);
	TAU_CHECK_INT_EQ(tau_compaction_plan_session(session, 1, &plan, &err), TAU_OK);
	TAU_CHECK(plan.valid);
	TAU_CHECK_STR_EQ(plan.first_kept_entry_id, user2);
	TAU_CHECK(plan.previous_summary == NULL);
	TAU_CHECK_INT_EQ(plan.message_count, 2);
	TAU_CHECK_INT_EQ(plan.messages[0].role, TAU_AI_ROLE_USER);
	TAU_CHECK_STR_EQ(plan.messages[0].content[0].text, "u1");
	TAU_CHECK_STR_EQ(plan.messages[1].content[0].text, "a1");
	TAU_CHECK(plan.tokens_before > 0);

	tau_str_init(&summary);
	memset(&usage, 0, sizeof(usage));
	TAU_CHECK_INT_EQ(tau_compaction_summarize(&provider, NULL, NULL, "faux", "faux",
											 plan.messages, plan.message_count, NULL, NULL,
											 NULL, &summary, &usage, &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(summary.data, "summary text");
	TAU_CHECK_INT_EQ(tau_compaction_apply(session, &plan, summary.data, &usage, NULL, &err),
					 TAU_OK);
	tau_str_free(&summary);
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 5);
	TAU_CHECK_INT_EQ(tau_session_active_messages(session, &active, &active_len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(active_len, 3);
	TAU_CHECK_INT_EQ(active[0].role, TAU_AI_ROLE_USER);
	TAU_CHECK(strstr(active[0].content[0].text, "summary text") != NULL);
	TAU_CHECK_STR_EQ(active[1].content[0].text, "u2");
	TAU_CHECK_STR_EQ(active[2].content[0].text, "a2");
	tau_session_active_messages_free(active, active_len);
	active = NULL;

	init_text_message(&message, TAU_AI_ROLE_USER, 5, "u3");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &user3, &err), TAU_OK);
	tau_ai_message_free(&message);
	init_text_message(&message, TAU_AI_ROLE_ASSISTANT, 6, "a3");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &assistant3, &err), TAU_OK);
	tau_ai_message_free(&message);

	tau_compaction_plan_init(&next);
	TAU_CHECK_INT_EQ(tau_compaction_plan_session(session, 1, &next, &err), TAU_OK);
	TAU_CHECK(next.valid);
	TAU_CHECK_STR_EQ(next.first_kept_entry_id, user3);
	TAU_CHECK_STR_EQ(next.previous_summary, "summary text");
	TAU_CHECK_INT_EQ(next.message_count, 2);
	TAU_CHECK_STR_EQ(next.messages[0].content[0].text, "u2");
	TAU_CHECK_STR_EQ(next.messages[1].content[0].text, "a2");
	tau_compaction_plan_free(&next);

	/* A budget larger than the remaining branch yields no cut. */
	TAU_CHECK_INT_EQ(tau_session_branch(session, user3, &err), TAU_OK);
	tau_compaction_plan_init(&next);
	TAU_CHECK_INT_EQ(tau_compaction_plan_session(session, 1000, &next, &err), TAU_OK);
	TAU_CHECK(!next.valid);
	tau_compaction_plan_free(&next);

	tau_compaction_plan_free(&plan);
	tau_ai_faux_free(&faux);
	tau_session_free(session);
	free(user1);
	free(assistant1);
	free(user2);
	free(assistant2);
	free(user3);
	free(assistant3);
}

static void test_run(void) {
	tau_session *session = NULL;
	tau_ai_faux faux;
	tau_ai_provider faux_provider;
	tau_ai_provider capture_provider;
	capture_state capture;
	tau_compaction_options options;
	tau_compaction_result result;
	tau_str json;
	tau_err err;
	char *user1 = NULL;
	char *assistant1 = NULL;
	char *user2 = NULL;
	char *assistant2 = NULL;
	int rc;

	tau_err_clear(&err);
	tau_ai_faux_init(&faux);
	TAU_CHECK_INT_EQ(tau_ai_faux_set_text(&faux, "run summary", 11, &err), TAU_OK);
	faux_provider = tau_ai_provider_faux(&faux);
	memset(&capture, 0, sizeof(capture));
	capture.inner = &faux_provider;
	memset(&capture_provider, 0, sizeof(capture_provider));
	capture_provider.api = "faux";
	capture_provider.state = &capture;
	capture_provider.stream = capture_stream;

	TAU_CHECK_INT_EQ(tau_session_new("/tmp", NULL, &session, &err), TAU_OK);
	append_text(session, TAU_AI_ROLE_USER, 1, "u1", &user1);
	append_text(session, TAU_AI_ROLE_ASSISTANT, 2, "a1", &assistant1);
	append_text(session, TAU_AI_ROLE_USER, 3, "u2", &user2);
	append_text(session, TAU_AI_ROLE_ASSISTANT, 4, "a2", &assistant2);

	memset(&options, 0, sizeof(options));
	options.provider = &capture_provider;
	options.provider_id = "faux";
	options.model_id = "faux";
	options.keep_recent_tokens = 1;
	options.custom_instructions = "custom focus";
	options.require_plan = true;

	tau_compaction_result_init(&result);
	rc = tau_compaction_run(session, &options, &result, &err);
	TAU_CHECK_INT_EQ(rc, TAU_OK);
	TAU_CHECK(result.applied);
	TAU_CHECK_STR_EQ(result.summary, "run summary");
	TAU_CHECK_STR_EQ(result.first_kept_entry_id, user2);
	TAU_CHECK(result.entry_id != NULL);
	TAU_CHECK(result.tokens_before > 0);
	TAU_CHECK(result.estimated_tokens_after > 0);
	TAU_CHECK(capture.saw_custom);
	TAU_CHECK_INT_EQ(tau_session_entry_count(session), 5);

	tau_str_init(&json);
	TAU_CHECK_INT_EQ(tau_compaction_result_to_json(&result, &json, &err), TAU_OK);
	TAU_CHECK(strstr(json.data, "\"summary\":\"run summary\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"firstKeptEntryId\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"tokensBefore\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"estimatedTokensAfter\"") != NULL);
	TAU_CHECK(strstr(json.data, "\"usage\"") != NULL);
	tau_str_free(&json);
	tau_compaction_result_free(&result);

	/* A manual run on an already compacted branch is an error. */
	tau_compaction_result_init(&result);
	rc = tau_compaction_run(session, &options, &result, &err);
	TAU_CHECK_INT_EQ(rc, TAU_ERR_STATE);
	TAU_CHECK(!result.applied);
	TAU_CHECK(strstr(err.message, "Nothing to compact") != NULL);
	tau_compaction_result_free(&result);

	/* The same no-op is allowed for automatic compaction. */
	options.require_plan = false;
	tau_compaction_result_init(&result);
	rc = tau_compaction_run(session, &options, &result, &err);
	TAU_CHECK_INT_EQ(rc, TAU_OK);
	TAU_CHECK(!result.applied);
	tau_compaction_result_free(&result);

	tau_ai_faux_free(&faux);
	tau_session_free(session);
	free(user1);
	free(assistant1);
	free(user2);
	free(assistant2);
}

int main(void) {
	test_estimate_and_threshold();
	test_plan_and_apply();
	test_run();
	TAU_TEST_REPORT("test_compaction");
}
