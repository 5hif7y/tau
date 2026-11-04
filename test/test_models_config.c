#include "coding/models_config.h"

#include "ai/model.h"
#include "core/err.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void write_text(const char *path, const char *text) {
	FILE *file = fopen(path, "wb");

	TAU_CHECK(file != NULL);
	if (file != NULL) {
		fwrite(text, 1, strlen(text), file);
		fclose(file);
	}
}

static void join_path(tau_str *out, const char *base, const char *child) {
	tau_err err;

	tau_str_init(out);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_path_join(out, base, child, &err), TAU_OK);
}

static void test_custom_models(void) {
	static const char body[] =
		"{\n"
		"  \"providers\": {\n"
		"    \"ollama\": {\n"
		"      \"name\": \"Ollama\",\n"
		"      \"baseUrl\": \"http://127.0.0.1:11434/v1\",\n"
		"      \"api\": \"openai-completions\",\n"
		"      \"models\": [\n"
		"        {\"id\": \"llama3.1\", \"name\": \"Llama 3.1\",\n"
		"         \"contextWindow\": 131072, \"maxTokens\": 8192,\n"
		"         \"reasoning\": false, \"input\": [\"text\", \"image\"]},\n"
		"        {\"id\": \"qwen2.5\", \"contextWindow\": 32768}\n"
		"      ]\n"
		"    },\n"
		"    \"llamacpp\": {\n"
		"      \"baseUrl\": \"http://127.0.0.1:8080/v1\",\n"
		"      \"api\": \"openai-completions\",\n"
		"      \"models\": [{\"id\": \"local\", \"maxTokens\": 4096}]\n"
		"    }\n"
		"  }\n"
		"}\n";
	const tau_ai_model *model;
	const tau_ai_model *matches[16];
	tau_str dir;
	tau_str agent;
	tau_str cwd;
	tau_str path;
	tau_err err;
	size_t count;

	tau_ai_catalog_reset_custom();
	tau_str_init(&dir);
	tau_str_init(&agent);
	tau_str_init(&cwd);
	tau_str_init(&path);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	join_path(&agent, dir.data, "agent");
	join_path(&cwd, dir.data, "project");
	TAU_CHECK_INT_EQ(mkdir(agent.data, 0700), 0);
	TAU_CHECK_INT_EQ(mkdir(cwd.data, 0700), 0);
	join_path(&path, agent.data, "models.json");
	write_text(path.data, body);

	TAU_CHECK_INT_EQ(tau_models_config_load(cwd.data, agent.data, false, &err), TAU_OK);
	model = tau_ai_catalog_find("ollama", "llama3.1");
	TAU_CHECK(model != NULL);
	if (model != NULL) {
		TAU_CHECK_STR_EQ(model->name, "Llama 3.1");
		TAU_CHECK_STR_EQ(model->api, "openai-completions");
		TAU_CHECK_STR_EQ(model->base_url, "http://127.0.0.1:11434/v1");
		TAU_CHECK_STR_EQ(model->api_key, "");
		TAU_CHECK_INT_EQ(model->context_window, 131072);
		TAU_CHECK_INT_EQ(model->max_tokens, 8192);
		TAU_CHECK(model->supports_tools);
		TAU_CHECK(model->supports_images);
	}
	model = tau_ai_catalog_find("ollama", "qwen2.5");
	TAU_CHECK(model != NULL);
	if (model != NULL) {
		TAU_CHECK_STR_EQ(model->name, "qwen2.5");
		TAU_CHECK_INT_EQ(model->context_window, 32768);
		TAU_CHECK_INT_EQ(model->max_tokens, 16384);
		TAU_CHECK(!model->supports_images);
	}
	model = tau_ai_catalog_find("llamacpp", "local");
	TAU_CHECK(model != NULL);
	if (model != NULL) {
		TAU_CHECK_INT_EQ(model->max_tokens, 4096);
	}
	/* Built-in entries remain available alongside custom ones. */
	TAU_CHECK(tau_ai_catalog_find("anthropic", "claude-sonnet-4-5") != NULL);

	count = tau_ai_catalog_search("llama", matches, 16);
	TAU_CHECK(count >= 2);
	if (count >= 2) {
		TAU_CHECK_STR_EQ(matches[0]->provider, "ollama");
	}
	count = tau_ai_catalog_search("llamacpp", matches, 16);
	TAU_CHECK(count >= 1);
	if (count >= 1) {
		TAU_CHECK_STR_EQ(matches[0]->id, "local");
	}

	tau_ai_catalog_reset_custom();
	TAU_CHECK(tau_ai_catalog_find("ollama", "llama3.1") == NULL);
	tau_str_free(&path);
	tau_str_free(&cwd);
	tau_str_free(&agent);
	tau_str_free(&dir);
}

static void test_project_override_and_trust(void) {
	static const char global_body[] =
		"{\"providers\":{\"ollama\":{\"baseUrl\":\"http://127.0.0.1:1/v1\","
		"\"api\":\"openai-completions\",\"models\":[{\"id\":\"m\",\"contextWindow\":1000}]}}}";
	static const char project_body[] =
		"{\"providers\":{\"ollama\":{\"baseUrl\":\"http://127.0.0.1:2/v1\","
		"\"api\":\"openai-completions\",\"models\":[{\"id\":\"m\",\"contextWindow\":2000}]}}}";
	const tau_ai_model *model;
	tau_str dir;
	tau_str agent;
	tau_str project;
	tau_str pi;
	tau_str path;
	tau_err err;

	tau_ai_catalog_reset_custom();
	tau_str_init(&dir);
	tau_str_init(&agent);
	tau_str_init(&project);
	tau_str_init(&pi);
	tau_str_init(&path);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	join_path(&agent, dir.data, "agent");
	join_path(&project, dir.data, "project");
	join_path(&pi, project.data, ".pi");
	TAU_CHECK_INT_EQ(mkdir(agent.data, 0700), 0);
	TAU_CHECK_INT_EQ(mkdir(project.data, 0700), 0);
	TAU_CHECK_INT_EQ(mkdir(pi.data, 0700), 0);
	join_path(&path, agent.data, "models.json");
	write_text(path.data, global_body);
	tau_str_free(&path);
	join_path(&path, pi.data, "models.json");
	write_text(path.data, project_body);

	TAU_CHECK_INT_EQ(tau_models_config_load(project.data, agent.data, false, &err), TAU_OK);
	model = tau_ai_catalog_find("ollama", "m");
	TAU_CHECK(model != NULL);
	if (model != NULL) {
		TAU_CHECK_INT_EQ(model->context_window, 1000);
	}
	/* Project entries are ignored without trust. */
	TAU_CHECK_INT_EQ(tau_models_config_load(project.data, agent.data, true, &err), TAU_OK);
	model = tau_ai_catalog_find("ollama", "m");
	TAU_CHECK(model != NULL);
	if (model != NULL) {
		TAU_CHECK_INT_EQ(model->context_window, 2000);
		TAU_CHECK_STR_EQ(model->base_url, "http://127.0.0.1:2/v1");
	}
	tau_ai_catalog_reset_custom();
	tau_str_free(&path);
	tau_str_free(&pi);
	tau_str_free(&project);
	tau_str_free(&agent);
	tau_str_free(&dir);
}

static void test_api_key_and_auth_header(void) {
	static const char body[] =
		"{\"providers\":{\"remote\":{\"baseUrl\":\"https://example.test/v1\","
		"\"api\":\"openai-completions\",\"authHeader\":true,"
		"\"apiKey\":\"$TAU_TEST_MODELS_KEY\","
		"\"models\":[{\"id\":\"m\"}]}}}";
	static const char missing[] =
		"{\"providers\":{\"remote\":{\"baseUrl\":\"https://example.test/v1\","
		"\"api\":\"openai-completions\",\"authHeader\":true,"
		"\"models\":[{\"id\":\"m\"}]}}}";
	const tau_ai_model *model;
	tau_str dir;
	tau_str agent;
	tau_str cwd;
	tau_str path;
	tau_err err;

	tau_ai_catalog_reset_custom();
	tau_str_init(&dir);
	tau_str_init(&agent);
	tau_str_init(&cwd);
	tau_str_init(&path);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	join_path(&agent, dir.data, "agent");
	join_path(&cwd, dir.data, "project");
	TAU_CHECK_INT_EQ(mkdir(agent.data, 0700), 0);
	TAU_CHECK_INT_EQ(mkdir(cwd.data, 0700), 0);
	join_path(&path, agent.data, "models.json");

	TAU_CHECK_INT_EQ(setenv("TAU_TEST_MODELS_KEY", "secret-key", 1), 0);
	write_text(path.data, body);
	TAU_CHECK_INT_EQ(tau_models_config_load(cwd.data, agent.data, false, &err), TAU_OK);
	model = tau_ai_catalog_find("remote", "m");
	TAU_CHECK(model != NULL);
	if (model != NULL) {
		TAU_CHECK_STR_EQ(model->api_key, "secret-key");
	}

	/* authHeader without a resolvable key is a configuration error. */
	write_text(path.data, missing);
	TAU_CHECK_INT_EQ(tau_models_config_load(cwd.data, agent.data, false, &err),
					 TAU_ERR_INVALID);
	TAU_CHECK(tau_ai_catalog_find("remote", "m") == NULL);
	unsetenv("TAU_TEST_MODELS_KEY");
	tau_ai_catalog_reset_custom();
	tau_str_free(&path);
	tau_str_free(&cwd);
	tau_str_free(&agent);
	tau_str_free(&dir);
}

static void test_invalid_config(void) {
	static const char bad_api[] =
		"{\"providers\":{\"x\":{\"baseUrl\":\"http://127.0.0.1/v1\","
		"\"api\":\"gemini\",\"models\":[{\"id\":\"m\"}]}}}";
	static const char no_models[] =
		"{\"providers\":{\"x\":{\"baseUrl\":\"http://127.0.0.1/v1\","
		"\"api\":\"openai-completions\"}}}";
	tau_str dir;
	tau_str agent;
	tau_str cwd;
	tau_str path;
	tau_err err;

	tau_ai_catalog_reset_custom();
	tau_str_init(&dir);
	tau_str_init(&agent);
	tau_str_init(&cwd);
	tau_str_init(&path);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	join_path(&agent, dir.data, "agent");
	join_path(&cwd, dir.data, "project");
	TAU_CHECK_INT_EQ(mkdir(agent.data, 0700), 0);
	TAU_CHECK_INT_EQ(mkdir(cwd.data, 0700), 0);
	join_path(&path, agent.data, "models.json");

	write_text(path.data, "not json");
	TAU_CHECK_INT_EQ(tau_models_config_load(cwd.data, agent.data, false, &err), TAU_ERR_JSON);
	write_text(path.data, bad_api);
	TAU_CHECK_INT_EQ(tau_models_config_load(cwd.data, agent.data, false, &err),
					 TAU_ERR_INVALID);
	write_text(path.data, no_models);
	TAU_CHECK_INT_EQ(tau_models_config_load(cwd.data, agent.data, false, &err),
					 TAU_ERR_INVALID);
	TAU_CHECK(tau_ai_catalog_find("x", "m") == NULL);
	tau_ai_catalog_reset_custom();
	tau_str_free(&path);
	tau_str_free(&cwd);
	tau_str_free(&agent);
	tau_str_free(&dir);
}

int main(void) {
	test_custom_models();
	test_project_override_and_trust();
	test_api_key_and_auth_header();
	test_invalid_config();
	TAU_TEST_REPORT("test_models_config");
}
