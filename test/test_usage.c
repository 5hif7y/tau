#include "coding/session.h"
#include "coding/usage.h"

#include "ai/types.h"
#include "core/err.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "test.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool near_double(double actual, double expected) {
	double difference = actual - expected;

	return difference < 0.0000001 && difference > -0.0000001;
}

static void set_usage(tau_ai_usage *usage, uint64_t input, uint64_t output,
					  uint64_t cache_read, uint64_t cache_write, double cost_input,
					  double cost_output, double cost_cache_read, double cost_cache_write,
					  double cost_total) {
	memset(usage, 0, sizeof(*usage));
	usage->input = input;
	usage->output = output;
	usage->cache_read = cache_read;
	usage->cache_write = cache_write;
	usage->cost_input = cost_input;
	usage->cost_output = cost_output;
	usage->cost_cache_read = cost_cache_read;
	usage->cost_cache_write = cost_cache_write;
	usage->cost_total = cost_total;
}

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

static void init_assistant_message(tau_ai_message *message, int64_t timestamp,
								   const tau_ai_usage *usage, size_t tool_calls) {
	tau_ai_content *content;
	tau_err err;
	size_t i;

	tau_ai_message_init(message, TAU_AI_ROLE_ASSISTANT, timestamp);
	TAU_CHECK_INT_EQ(tau_ai_message_set_meta(message, "test", "model", &err), TAU_OK);
	content = tau_ai_message_add(message, TAU_AI_CONTENT_TEXT, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_text(content, "answer", 6, &err), TAU_OK);
	}
	for (i = 0; i < tool_calls; i++) {
		char call_id[32];

		content = tau_ai_message_add(message, TAU_AI_CONTENT_TOOL_CALL, &err);
		TAU_CHECK(content != NULL);
		if (content == NULL) {
			continue;
		}
		snprintf(call_id, sizeof(call_id), "call-%zu", i);
		TAU_CHECK_INT_EQ(tau_ai_content_set_tool_call(content, call_id, "read", "{}", &err),
						 TAU_OK);
	}
	message->usage = *usage;
	message->stop_reason = tool_calls != 0 ? TAU_AI_STOP_TOOL_USE : TAU_AI_STOP_STOP;
}

static void init_tool_result(tau_ai_message *message, int64_t timestamp,
							 const tau_ai_usage *usage) {
	tau_ai_content *content;
	tau_err err;

	tau_ai_message_init(message, TAU_AI_ROLE_TOOL_RESULT, timestamp);
	content = tau_ai_message_add(message, TAU_AI_CONTENT_TOOL_RESULT, &err);
	TAU_CHECK(content != NULL);
	if (content != NULL) {
		TAU_CHECK_INT_EQ(tau_ai_content_set_tool_result(content, "call-0", "read", "result", 6,
														false, &err),
						 TAU_OK);
	}
	message->usage = *usage;
}

static void check_totals(const tau_usage_totals *totals, uint64_t input, uint64_t output,
						 uint64_t cache_read, uint64_t cache_write, uint64_t total_tokens,
						 double cost_input, double cost_output, double cost_cache_read,
						 double cost_cache_write, double cost_total) {
	TAU_CHECK(totals->input == input);
	TAU_CHECK(totals->output == output);
	TAU_CHECK(totals->cache_read == cache_read);
	TAU_CHECK(totals->cache_write == cache_write);
	TAU_CHECK(totals->total_tokens == total_tokens);
	TAU_CHECK(near_double(totals->cost_input, cost_input));
	TAU_CHECK(near_double(totals->cost_output, cost_output));
	TAU_CHECK(near_double(totals->cost_cache_read, cost_cache_read));
	TAU_CHECK(near_double(totals->cost_cache_write, cost_cache_write));
	TAU_CHECK(near_double(totals->cost_total, cost_total));
}

static void test_usage_totals(void) {
	tau_usage_totals totals;
	tau_ai_usage usage;

	tau_usage_totals_init(&totals);
	check_totals(&totals, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);

	set_usage(&usage, 100, 20, 10, 5, 0.01, 0.02, 0.003, 0.004, 0.037);
	tau_usage_totals_add(&totals, &usage);
	check_totals(&totals, 100, 20, 10, 5, 135, 0.01, 0.02, 0.003, 0.004, 0.037);

	set_usage(&usage, UINT64_MAX, 1, UINT64_MAX, 1, 0, 0, 0, 0, 0);
	tau_usage_totals_add(&totals, &usage);
	TAU_CHECK(totals.input == UINT64_MAX);
	TAU_CHECK(totals.output == 21);
	TAU_CHECK(totals.cache_read == UINT64_MAX);
	TAU_CHECK(totals.cache_write == 6);
	TAU_CHECK(totals.total_tokens == UINT64_MAX);

	tau_usage_totals_add(&totals, NULL);
	check_totals(&totals, UINT64_MAX, 21, UINT64_MAX, 6, UINT64_MAX, 0.01, 0.02, 0.003, 0.004,
				 0.037);
}

static void test_session_stats(void) {
	tau_session *session = NULL;
	tau_session *loaded = NULL;
	tau_ai_message message;
	tau_session_entry_view view;
	tau_session_stats stats;
	tau_ai_usage assistant1_usage;
	tau_ai_usage assistant2_usage;
	tau_ai_usage assistant3_usage;
	tau_ai_usage tool_usage;
	tau_ai_usage entry_usage;
	tau_ai_usage compaction_usage;
	tau_str dir;
	tau_str path;
	tau_err err;
	char *user_id = NULL;
	char *assistant1_id = NULL;
	char *tool_id = NULL;
	char *assistant2_id = NULL;
	char *usage_id = NULL;
	char *compaction_id = NULL;
	char *assistant3_id = NULL;

	tau_str_init(&dir);
	tau_str_init(&path);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "usage.jsonl", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_new(dir.data, path.data, &session, &err), TAU_OK);

	set_usage(&assistant1_usage, 100, 20, 10, 5, 0.01, 0.02, 0.003, 0.004, 0.037);
	set_usage(&tool_usage, 5, 2, 0, 0, 0.0005, 0.001, 0, 0, 0.0015);
	set_usage(&assistant2_usage, 200, 40, 20, 10, 0.02, 0.04, 0.006, 0.008, 0.074);
	set_usage(&entry_usage, 7, 0, 3, 1, 0.0007, 0, 0.0003, 0.0001, 0.0011);
	set_usage(&compaction_usage, 3, 2, 0, 0, 0.0003, 0.0004, 0, 0, 0.0007);
	set_usage(&assistant3_usage, 11, 22, 0, 0, 0.0011, 0.0022, 0, 0, 0.0033);

	init_text_message(&message, TAU_AI_ROLE_USER, 1, "hello");
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &user_id, &err), TAU_OK);
	tau_ai_message_free(&message);

	init_assistant_message(&message, 2, &assistant1_usage, 2);
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &assistant1_id, &err),
					 TAU_OK);
	tau_ai_message_free(&message);

	init_tool_result(&message, 3, &tool_usage);
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &tool_id, &err), TAU_OK);
	tau_ai_message_free(&message);

	init_assistant_message(&message, 4, &assistant2_usage, 0);
	TAU_CHECK_INT_EQ(tau_session_append_message(session, &message, &assistant2_id, &err),
					 TAU_OK);
	tau_ai_message_free(&message);

	TAU_CHECK_INT_EQ(tau_session_append_usage(session, "cache_warm", "test", "model",
											 &entry_usage, "warm", &usage_id, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_append_compaction(session, "checkpoint", user_id, 123,
												  &compaction_usage, &compaction_id, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_append_model_change(session, "test", "other", NULL, &err),
					 TAU_OK);

	TAU_CHECK_INT_EQ(tau_session_stats_get(session, &stats, &err), TAU_OK);
	TAU_CHECK_INT_EQ(stats.user_messages, 1);
	TAU_CHECK_INT_EQ(stats.assistant_messages, 2);
	TAU_CHECK_INT_EQ(stats.tool_calls, 2);
	TAU_CHECK_INT_EQ(stats.tool_results, 1);
	TAU_CHECK_INT_EQ(stats.total_messages, 4);
	check_totals(&stats.usage, 315, 64, 33, 16, 428, 0.0315, 0.0614, 0.0093, 0.0121,
				 0.1143);

	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 1, &view), TAU_OK);
	TAU_CHECK(view.usage != NULL);
	TAU_CHECK(view.usage != NULL && view.usage->input == 100);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 4, &view), TAU_OK);
	TAU_CHECK(view.usage != NULL);
	TAU_CHECK(view.usage != NULL && view.usage->input == 7);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 5, &view), TAU_OK);
	TAU_CHECK(view.usage != NULL);
	TAU_CHECK(view.usage != NULL && view.usage->input == 3);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 6, &view), TAU_OK);
	TAU_CHECK(view.usage == NULL);

	TAU_CHECK_INT_EQ(tau_session_flush(session, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_open(path.data, &loaded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 7);
	TAU_CHECK_INT_EQ(tau_session_stats_get(loaded, &stats, &err), TAU_OK);
	TAU_CHECK_INT_EQ(stats.user_messages, 1);
	TAU_CHECK_INT_EQ(stats.assistant_messages, 2);
	TAU_CHECK_INT_EQ(stats.tool_calls, 2);
	TAU_CHECK_INT_EQ(stats.tool_results, 1);
	TAU_CHECK_INT_EQ(stats.total_messages, 4);
	check_totals(&stats.usage, 315, 64, 33, 16, 428, 0.0315, 0.0614, 0.0093, 0.0121,
				 0.1143);
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 4, &view), TAU_OK);
	TAU_CHECK(view.usage != NULL && view.usage->input == 7);
	TAU_CHECK_INT_EQ(tau_session_entry_at(loaded, 5, &view), TAU_OK);
	TAU_CHECK(view.usage != NULL && view.usage->input == 3);

	TAU_CHECK_INT_EQ(tau_session_branch(loaded, assistant1_id, &err), TAU_OK);
	init_assistant_message(&message, 5, &assistant3_usage, 0);
	TAU_CHECK_INT_EQ(tau_session_append_message(loaded, &message, &assistant3_id, &err),
					 TAU_OK);
	tau_ai_message_free(&message);
	TAU_CHECK_INT_EQ(tau_session_entry_count(loaded), 8);
	TAU_CHECK_INT_EQ(tau_session_stats_get(loaded, &stats, &err), TAU_OK);
	TAU_CHECK_INT_EQ(stats.assistant_messages, 3);
	TAU_CHECK_INT_EQ(stats.total_messages, 5);
	check_totals(&stats.usage, 326, 86, 33, 16, 461, 0.0326, 0.0636, 0.0093, 0.0121,
				 0.1176);

	TAU_CHECK_INT_EQ(tau_session_stats_get(NULL, &stats, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_session_stats_get(loaded, NULL, &err), TAU_ERR_INVALID);

	tau_session_free(loaded);
	tau_session_free(session);
	free(user_id);
	free(assistant1_id);
	free(tool_id);
	free(assistant2_id);
	free(usage_id);
	free(compaction_id);
	free(assistant3_id);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&path);
	tau_str_free(&dir);
}

static void test_branch_summary_usage(void) {
	tau_session *session = NULL;
	tau_session_entry_view view;
	tau_session_stats stats;
	tau_str dir;
	tau_str path;
	tau_err err;
	FILE *file;

	tau_str_init(&dir);
	tau_str_init(&path);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, dir.data, "branch.jsonl", &err), TAU_OK);
	file = fopen(path.data, "wb");
	TAU_CHECK(file != NULL);
	if (file != NULL) {
		fprintf(file,
				"{\"type\":\"session\",\"version\":3,\"id\":\"branch-test\","
				"\"timestamp\":\"2026-01-01T00:00:00.000Z\",\"cwd\":\"%s\"}\n",
				dir.data);
		fprintf(file,
				"{\"type\":\"branch_summary\",\"id\":\"b1\",\"parentId\":null,"
				"\"timestamp\":\"2026-01-01T00:00:01.000Z\",\"summary\":\"fork\","
				"\"usage\":{\"input\":9,\"output\":1,\"cacheRead\":2,"
				"\"cacheWrite\":3,\"cost\":{\"input\":0.001,\"output\":0.002,"
				"\"cacheRead\":0.0003,\"cacheWrite\":0.0004,\"total\":0.006}}}\n");
		TAU_CHECK_INT_EQ(fclose(file), 0);
	}
	TAU_CHECK_INT_EQ(tau_session_open(path.data, &session, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_session_stats_get(session, &stats, &err), TAU_OK);
	TAU_CHECK_INT_EQ(stats.total_messages, 0);
	check_totals(&stats.usage, 9, 1, 2, 3, 15, 0.001, 0.002, 0.0003, 0.0004, 0.006);
	TAU_CHECK_INT_EQ(tau_session_entry_at(session, 0, &view), TAU_OK);
	TAU_CHECK_STR_EQ(view.type, "branch_summary");
	TAU_CHECK(view.usage != NULL && view.usage->input == 9);
	tau_session_free(session);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(dir.data), 0);
	tau_str_free(&path);
	tau_str_free(&dir);
}

int main(void) {
	test_usage_totals();
	test_session_stats();
	test_branch_summary_usage();
	TAU_TEST_REPORT("test_usage");
}
