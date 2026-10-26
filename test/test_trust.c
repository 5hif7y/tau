#include "coding/trust.h"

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

static void join_path(tau_str *out, const char *a, const char *b) {
	tau_err err;

	tau_str_free(out);
	tau_str_init(out);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_path_join(out, a, b, &err), TAU_OK);
}

static void remove_tree(const char *path) {
	tau_fs_dir_entry *entries = NULL;
	size_t count = 0;
	tau_err err;
	size_t i;

	if (!tau_fs_exists(path)) {
		return;
	}
	if (!tau_fs_is_dir(path)) {
		tau_err_clear(&err);
		TAU_CHECK_INT_EQ(tau_fs_remove_file(path, &err), TAU_OK);
		return;
	}
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_fs_list_dir(path, &entries, &count, &err), TAU_OK);
	for (i = 0; i < count; i++) {
		tau_str child;

		tau_str_init(&child);
		join_path(&child, path, entries[i].name);
		remove_tree(child.data);
		tau_str_free(&child);
	}
	tau_fs_dir_entries_free(entries, count);
	TAU_CHECK_INT_EQ(rmdir(path), 0);
}

static void test_required(void) {
	tau_str base;
	tau_str project;
	tau_str config;
	tau_str path;
	tau_err err;
	bool required = false;

	tau_str_init(&base);
	tau_str_init(&project);
	tau_str_init(&config);
	tau_str_init(&path);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	join_path(&project, base.data, "project");
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(project.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_project_trust_required(project.data, &required, &err), TAU_OK);
	TAU_CHECK(!required);

	join_path(&config, project.data, ".pi");
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(config.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_project_trust_required(project.data, &required, &err), TAU_OK);
	TAU_CHECK(!required);

	join_path(&path, config.data, "settings.json");
	write_text(path.data, "{}");
	TAU_CHECK_INT_EQ(tau_project_trust_required(project.data, &required, &err), TAU_OK);
	TAU_CHECK(required);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);

	join_path(&path, config.data, "skills");
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_project_trust_required(project.data, &required, &err), TAU_OK);
	TAU_CHECK(required);
	TAU_CHECK_INT_EQ(rmdir(path.data), 0);

	join_path(&path, config.data, "themes");
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_project_trust_required(project.data, &required, &err), TAU_OK);
	TAU_CHECK(required);
	TAU_CHECK_INT_EQ(rmdir(path.data), 0);

	TAU_CHECK_INT_EQ(tau_project_trust_required(NULL, &required, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_project_trust_required(project.data, NULL, &err), TAU_ERR_INVALID);

	remove_tree(base.data);
	tau_str_free(&path);
	tau_str_free(&config);
	tau_str_free(&project);
	tau_str_free(&base);
}

static void test_store(void) {
	tau_str base;
	tau_str agent;
	tau_str project;
	tau_str child;
	tau_str project_canonical;
	tau_str child_canonical;
	tau_str trust_path;
	tau_str json;
	tau_err err;
	bool trusted = false;
	bool found = false;

	tau_str_init(&base);
	tau_str_init(&agent);
	tau_str_init(&project);
	tau_str_init(&child);
	tau_str_init(&project_canonical);
	tau_str_init(&child_canonical);
	tau_str_init(&trust_path);
	tau_str_init(&json);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	join_path(&agent, base.data, "agent");
	join_path(&project, base.data, "project");
	join_path(&child, project.data, "child");
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(agent.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(child.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_canonical(project.data, &project_canonical, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_canonical(child.data, &child_canonical, &err), TAU_OK);
	join_path(&trust_path, agent.data, "trust.json");

	TAU_CHECK_INT_EQ(tau_trust_store_get(agent.data, child.data, &trusted, &found, &err),
					 TAU_OK);
	TAU_CHECK(!found);

	TAU_CHECK_INT_EQ(tau_str_appendf(&json, &err, "{\"%s\":true,\"%s\":null}\n",
									 project_canonical.data, child_canonical.data),
					 TAU_OK);
	write_text(trust_path.data, json.data);
	TAU_CHECK_INT_EQ(tau_trust_store_get(agent.data, project.data, &trusted, &found, &err),
					 TAU_OK);
	TAU_CHECK(found);
	TAU_CHECK(trusted);
	TAU_CHECK_INT_EQ(tau_trust_store_get(agent.data, child.data, &trusted, &found, &err),
					 TAU_OK);
	TAU_CHECK(found);
	TAU_CHECK(trusted);

	tau_str_clear(&json);
	TAU_CHECK_INT_EQ(tau_str_appendf(&json, &err, "{\"%s\":true,\"%s\":false}\n",
									 project_canonical.data, child_canonical.data),
					 TAU_OK);
	write_text(trust_path.data, json.data);
	TAU_CHECK_INT_EQ(tau_trust_store_get(agent.data, child.data, &trusted, &found, &err),
					 TAU_OK);
	TAU_CHECK(found);
	TAU_CHECK(!trusted);

	tau_str_clear(&json);
	TAU_CHECK_INT_EQ(tau_str_appendf(&json, &err, "{\"%s\":false}\n",
									 project_canonical.data),
					 TAU_OK);
	write_text(trust_path.data, json.data);
	TAU_CHECK_INT_EQ(tau_trust_store_get(agent.data, child.data, &trusted, &found, &err),
					 TAU_OK);
	TAU_CHECK(found);
	TAU_CHECK(!trusted);

	write_text(trust_path.data, "{");
	TAU_CHECK_INT_EQ(tau_trust_store_get(agent.data, child.data, &trusted, &found, &err),
					 TAU_ERR_JSON);
	TAU_CHECK(strstr(err.message, "invalid trust store") != NULL);

	write_text(trust_path.data, "{\"path\":\"yes\"}");
	TAU_CHECK_INT_EQ(tau_trust_store_get(agent.data, child.data, &trusted, &found, &err),
					 TAU_ERR_JSON);
	write_text(trust_path.data, "[]");
	TAU_CHECK_INT_EQ(tau_trust_store_get(agent.data, child.data, &trusted, &found, &err),
					 TAU_ERR_JSON);

	TAU_CHECK_INT_EQ(tau_fs_remove_file(trust_path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_trust_store_get(agent.data, child.data, &trusted, &found, &err),
					 TAU_OK);
	TAU_CHECK(!found);
	TAU_CHECK_INT_EQ(tau_trust_store_get(NULL, child.data, &trusted, &found, &err),
					 TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_trust_store_get(agent.data, NULL, &trusted, &found, &err),
					 TAU_ERR_INVALID);

	remove_tree(base.data);
	tau_str_free(&json);
	tau_str_free(&trust_path);
	tau_str_free(&child_canonical);
	tau_str_free(&project_canonical);
	tau_str_free(&child);
	tau_str_free(&project);
	tau_str_free(&agent);
	tau_str_free(&base);
}

static void test_resolve(void) {
	tau_str base;
	tau_str agent;
	tau_str project;
	tau_str config;
	tau_str path;
	tau_str trust_path;
	tau_str canonical;
	tau_str json;
	tau_err err;
	bool trusted = false;

	tau_str_init(&base);
	tau_str_init(&agent);
	tau_str_init(&project);
	tau_str_init(&config);
	tau_str_init(&path);
	tau_str_init(&trust_path);
	tau_str_init(&canonical);
	tau_str_init(&json);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	join_path(&agent, base.data, "agent");
	join_path(&project, base.data, "project");
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(agent.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(project.data, &err), TAU_OK);
	join_path(&trust_path, agent.data, "trust.json");

	TAU_CHECK_INT_EQ(tau_project_trust_resolve(project.data, agent.data, false, false,
											   TAU_PROJECT_TRUST_ASK, &trusted, &err),
					 TAU_OK);
	TAU_CHECK(trusted);
	TAU_CHECK_INT_EQ(tau_project_trust_resolve(project.data, agent.data, true, false,
											   TAU_PROJECT_TRUST_ASK, &trusted, &err),
					 TAU_OK);
	TAU_CHECK(!trusted);

	join_path(&config, project.data, ".pi");
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(config.data, &err), TAU_OK);
	join_path(&path, config.data, "settings.json");
	write_text(path.data, "{}");

	TAU_CHECK_INT_EQ(tau_project_trust_resolve(project.data, agent.data, false, false,
											   TAU_PROJECT_TRUST_ASK, &trusted, &err),
					 TAU_OK);
	TAU_CHECK(!trusted);
	TAU_CHECK_INT_EQ(tau_project_trust_resolve(project.data, agent.data, false, false,
											   TAU_PROJECT_TRUST_ALWAYS, &trusted, &err),
					 TAU_OK);
	TAU_CHECK(trusted);
	TAU_CHECK_INT_EQ(tau_project_trust_resolve(project.data, agent.data, false, false,
											   TAU_PROJECT_TRUST_NEVER, &trusted, &err),
					 TAU_OK);
	TAU_CHECK(!trusted);
	TAU_CHECK_INT_EQ(tau_project_trust_resolve(project.data, agent.data, true, true,
											   TAU_PROJECT_TRUST_NEVER, &trusted, &err),
					 TAU_OK);
	TAU_CHECK(trusted);

	TAU_CHECK_INT_EQ(tau_path_canonical(project.data, &canonical, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_str_appendf(&json, &err, "{\"%s\":true}\n", canonical.data),
					 TAU_OK);
	write_text(trust_path.data, json.data);
	TAU_CHECK_INT_EQ(tau_project_trust_resolve(project.data, agent.data, false, false,
											   TAU_PROJECT_TRUST_ASK, &trusted, &err),
					 TAU_OK);
	TAU_CHECK(trusted);

	write_text(trust_path.data, "{\"other\":false}");
	TAU_CHECK_INT_EQ(tau_project_trust_resolve(project.data, agent.data, false, false,
											   TAU_PROJECT_TRUST_NEVER, &trusted, &err),
					 TAU_OK);
	TAU_CHECK(!trusted);

	TAU_CHECK_INT_EQ(tau_project_trust_resolve(NULL, agent.data, false, false,
											   TAU_PROJECT_TRUST_ASK, &trusted, &err),
					 TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_project_trust_resolve(project.data, NULL, false, false,
											   TAU_PROJECT_TRUST_ASK, &trusted, &err),
					 TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_project_trust_resolve(project.data, agent.data, false, false,
											   TAU_PROJECT_TRUST_ASK, NULL, &err),
					 TAU_ERR_INVALID);

	remove_tree(base.data);
	tau_str_free(&json);
	tau_str_free(&canonical);
	tau_str_free(&trust_path);
	tau_str_free(&path);
	tau_str_free(&config);
	tau_str_free(&project);
	tau_str_free(&agent);
	tau_str_free(&base);
}

int main(void) {
	test_required();
	test_store();
	test_resolve();
	TAU_TEST_REPORT("test_trust");
}
