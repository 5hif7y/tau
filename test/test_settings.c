#include "coding/settings.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void write_text(const char *path, const char *text) {
	tau_err err;

	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_fs_write_file(path, text, strlen(text), &err), TAU_OK);
}

static void test_load_layers(void) {
	tau_str base;
	tau_str global;
	tau_str project;
	tau_str project_config;
	tau_str global_file;
	tau_str project_file;
	tau_settings settings;
	tau_err err;

	tau_str_init(&base);
	tau_str_init(&global);
	tau_str_init(&project);
	tau_str_init(&project_config);
	tau_str_init(&global_file);
	tau_str_init(&project_file);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&global, base.data, "global", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project, base.data, "project", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project_config, project.data, ".pi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(global.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(project_config.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&global_file, global.data, "settings.json", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project_file, project_config.data, "settings.json", &err),
					 TAU_OK);
	write_text(global_file.data,
			   "{\"defaultProvider\":\"anthropic\",\"defaultModel\":\"claude-haiku-4-5\","
			   "\"defaultThinkingLevel\":\"low\",\"defaultTools\":[\"read\",\"bash\"],"
			   "\"compaction\":{\"enabled\":false,\"reserveTokens\":100,"
			   "\"keepRecentTokens\":200}}");
	write_text(project_file.data,
			   "{\"defaultModel\":\"claude-sonnet-4-5\","
			   "\"defaultTools\":[\"+edit\",\"-bash\"],"
			   "\"compaction\":{\"reserveTokens\":300}}");
	TAU_CHECK_INT_EQ(setenv("TAU_CODING_AGENT_DIR", global.data, 1), 0);
	tau_settings_init(&settings);
	TAU_CHECK_INT_EQ(tau_settings_load(project.data, &settings, &err), TAU_OK);
	TAU_CHECK_STR_EQ(settings.default_provider, "anthropic");
	TAU_CHECK_STR_EQ(settings.default_model, "claude-sonnet-4-5");
	TAU_CHECK_STR_EQ(settings.default_thinking_level, "low");
	TAU_CHECK_INT_EQ(settings.default_tool_count, 2);
	TAU_CHECK_STR_EQ(settings.default_tools[0], "read");
	TAU_CHECK_STR_EQ(settings.default_tools[1], "edit");
	TAU_CHECK(!settings.compaction_enabled);
	TAU_CHECK_INT_EQ(settings.compaction_reserve_tokens, 300);
	TAU_CHECK_INT_EQ(settings.compaction_keep_recent_tokens, 200);
	tau_settings_free(&settings);

	write_text(project_file.data, "{\"defaultTools\":[\"write\"]}");
	tau_settings_init(&settings);
	TAU_CHECK_INT_EQ(tau_settings_load(project.data, &settings, &err), TAU_OK);
	TAU_CHECK_INT_EQ(settings.default_tool_count, 1);
	TAU_CHECK_STR_EQ(settings.default_tools[0], "write");
	tau_settings_free(&settings);

	write_text(global_file.data, "{\"defaultProvider\":\"anthropic\"}");
	write_text(project_file.data, "{\"defaultTools\":[\"+edit\",\"-bash\"]}");
	tau_settings_init(&settings);
	TAU_CHECK_INT_EQ(tau_settings_load(project.data, &settings, &err), TAU_OK);
	TAU_CHECK_INT_EQ(settings.default_tool_count, 6);
	TAU_CHECK_STR_EQ(settings.default_tools[0], "read");
	TAU_CHECK_STR_EQ(settings.default_tools[1], "edit");
	TAU_CHECK_STR_EQ(settings.default_tools[2], "write");
	tau_settings_free(&settings);

	write_text(project_file.data, "{\"defaultThinkingLevel\":\"nope\"}");
	tau_settings_init(&settings);
	TAU_CHECK_INT_EQ(tau_settings_load(project.data, &settings, &err), TAU_ERR_INVALID);
	tau_settings_free(&settings);

	write_text(project_file.data, "{");
	tau_settings_init(&settings);
	TAU_CHECK_INT_EQ(tau_settings_load(project.data, &settings, &err), TAU_ERR_JSON);
	TAU_CHECK(strstr(err.message, "invalid settings file") != NULL);
	tau_settings_free(&settings);

	TAU_CHECK_INT_EQ(tau_fs_remove_file(project_file.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(global_file.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(project_config.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project.data), 0);
	TAU_CHECK_INT_EQ(rmdir(global.data), 0);
	TAU_CHECK_INT_EQ(rmdir(base.data), 0);
	tau_str_free(&project_file);
	tau_str_free(&global_file);
	tau_str_free(&project_config);
	tau_str_free(&project);
	tau_str_free(&global);
	tau_str_free(&base);
}

static void test_trust_settings(void) {
	tau_str base;
	tau_str global;
	tau_str project;
	tau_str project_config;
	tau_str global_file;
	tau_str project_file;
	tau_settings settings;
	tau_err err;

	tau_str_init(&base);
	tau_str_init(&global);
	tau_str_init(&project);
	tau_str_init(&project_config);
	tau_str_init(&global_file);
	tau_str_init(&project_file);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&global, base.data, "global", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project, base.data, "project", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project_config, project.data, ".pi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(global.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(project_config.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&global_file, global.data, "settings.json", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project_file, project_config.data, "settings.json", &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(setenv("TAU_CODING_AGENT_DIR", global.data, 1), 0);

	write_text(global_file.data, "{\"defaultProjectTrust\":\"always\"}");
	write_text(project_file.data,
			   "{\"defaultProjectTrust\":\"never\",\"defaultModel\":\"project-model\"}");
	tau_settings_init(&settings);
	TAU_CHECK_INT_EQ(tau_settings_load_trusted(project.data, true, &settings, &err), TAU_OK);
	TAU_CHECK_INT_EQ(settings.default_project_trust, TAU_PROJECT_TRUST_ALWAYS);
	TAU_CHECK_STR_EQ(settings.default_model, "project-model");
	TAU_CHECK_INT_EQ(tau_settings_load_trusted(project.data, false, &settings, &err), TAU_OK);
	TAU_CHECK_INT_EQ(settings.default_project_trust, TAU_PROJECT_TRUST_ALWAYS);
	TAU_CHECK(settings.default_model == NULL);

	write_text(global_file.data, "{\"defaultProjectTrust\":\"never\"}");
	TAU_CHECK_INT_EQ(tau_settings_load_trusted(project.data, false, &settings, &err), TAU_OK);
	TAU_CHECK_INT_EQ(settings.default_project_trust, TAU_PROJECT_TRUST_NEVER);

	write_text(global_file.data, "{\"defaultProjectTrust\":\"nope\"}");
	TAU_CHECK_INT_EQ(tau_settings_load_trusted(project.data, false, &settings, &err), TAU_OK);
	TAU_CHECK_INT_EQ(settings.default_project_trust, TAU_PROJECT_TRUST_ASK);

	TAU_CHECK_INT_EQ(tau_fs_remove_file(global_file.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_settings_load_trusted(project.data, true, &settings, &err), TAU_OK);
	TAU_CHECK_INT_EQ(settings.default_project_trust, TAU_PROJECT_TRUST_ASK);
	TAU_CHECK_STR_EQ(settings.default_model, "project-model");

	tau_settings_free(&settings);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(project_file.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(project_config.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project.data), 0);
	TAU_CHECK_INT_EQ(rmdir(global.data), 0);
	TAU_CHECK_INT_EQ(rmdir(base.data), 0);
	tau_str_free(&project_file);
	tau_str_free(&global_file);
	tau_str_free(&project_config);
	tau_str_free(&project);
	tau_str_free(&global);
	tau_str_free(&base);
}

static void test_defaults(void) {
	tau_str base;
	tau_settings settings;
	tau_err err;

	tau_str_init(&base);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	TAU_CHECK_INT_EQ(setenv("TAU_CODING_AGENT_DIR", base.data, 1), 0);
	tau_settings_init(&settings);
	TAU_CHECK_INT_EQ(tau_settings_load(base.data, &settings, &err), TAU_OK);
	TAU_CHECK(settings.default_provider == NULL);
	TAU_CHECK(settings.default_model == NULL);
	TAU_CHECK(settings.default_thinking_level == NULL);
	TAU_CHECK_INT_EQ(settings.default_tool_count, 0);
	TAU_CHECK(settings.compaction_enabled);
	TAU_CHECK_INT_EQ(settings.compaction_reserve_tokens, 16384);
	TAU_CHECK_INT_EQ(settings.compaction_keep_recent_tokens, 20000);
	TAU_CHECK_INT_EQ(settings.default_project_trust, TAU_PROJECT_TRUST_ASK);
	tau_settings_free(&settings);
	TAU_CHECK_INT_EQ(rmdir(base.data), 0);
	tau_str_free(&base);
}

int main(void) {
	test_load_layers();
	test_trust_settings();
	test_defaults();
	TAU_TEST_REPORT("test_settings");
}
