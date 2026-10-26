#include "coding/resources.h"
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

static void test_context_discovery(void) {
	tau_str base;
	tau_str agent;
	tau_str project;
	tau_str sub;
	tau_str config;
	tau_str path;
	tau_context_files files;
	tau_err err;

	tau_str_init(&base);
	tau_str_init(&agent);
	tau_str_init(&project);
	tau_str_init(&sub);
	tau_str_init(&config);
	tau_str_init(&path);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&agent, base.data, "agent", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project, base.data, "project", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&sub, project.data, "sub", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&config, sub.data, ".pi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(agent.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(sub.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(config.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, agent.data, "AGENTS.md", &err), TAU_OK);
	write_text(path.data, "global rules");
	TAU_CHECK_INT_EQ(tau_path_join(&path, project.data, "AGENTS.md", &err), TAU_OK);
	write_text(path.data, "root rules");
	TAU_CHECK_INT_EQ(tau_path_join(&path, sub.data, "AGENTS.override.md", &err), TAU_OK);
	write_text(path.data, "override rules");
	TAU_CHECK_INT_EQ(tau_path_join(&path, sub.data, "CLAUDE.md", &err), TAU_OK);
	write_text(path.data, "claude rules");

	tau_context_files_init(&files);
	TAU_CHECK_INT_EQ(tau_context_files_load(sub.data, agent.data, &files, &err), TAU_OK);
	TAU_CHECK_INT_EQ(files.len, 3);
	TAU_CHECK(strstr(files.files[0].path, "agent/AGENTS.md") != NULL);
	TAU_CHECK_STR_EQ(files.files[0].content, "global rules");
	TAU_CHECK(strstr(files.files[1].path, "project/AGENTS.md") != NULL);
	TAU_CHECK_STR_EQ(files.files[1].content, "root rules");
	TAU_CHECK(strstr(files.files[2].path, "sub/AGENTS.override.md") != NULL);
	TAU_CHECK_STR_EQ(files.files[2].content, "override rules");
	tau_context_files_free(&files);

	tau_context_files_init(&files);
	TAU_CHECK_INT_EQ(tau_context_files_load(config.data, NULL, &files, &err), TAU_OK);
	TAU_CHECK_INT_EQ(files.len, 2);
	tau_context_files_free(&files);

	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, sub.data, "AGENTS.override.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, project.data, "AGENTS.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, agent.data, "AGENTS.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(config.data), 0);
	TAU_CHECK_INT_EQ(rmdir(sub.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project.data), 0);
	TAU_CHECK_INT_EQ(rmdir(agent.data), 0);
	TAU_CHECK_INT_EQ(rmdir(base.data), 0);
	tau_str_free(&path);
	tau_str_free(&config);
	tau_str_free(&sub);
	tau_str_free(&project);
	tau_str_free(&agent);
	tau_str_free(&base);
}

static void test_prompt_files_and_build(void) {
	tau_str base;
	tau_str agent;
	tau_str project;
	tau_str config;
	tau_str path;
	tau_str input;
	tau_str system;
	tau_str append;
	tau_str prompt;
	tau_context_files files;
	tau_agent_tool tools[4];
	tau_skills skills;
	tau_skill skill;
	char demo_name[] = "demo";
	char demo_description[] = "Demo skill";
	char demo_file[] = "/tmp/demo/SKILL.md";
	char demo_dir[] = "/tmp/demo";
	tau_err err;
	bool found = false;

	tau_str_init(&base);
	tau_str_init(&agent);
	tau_str_init(&project);
	tau_str_init(&config);
	tau_str_init(&path);
	tau_str_init(&input);
	tau_str_init(&system);
	tau_str_init(&append);
	tau_str_init(&prompt);
	memset(&skills, 0, sizeof(skills));
	memset(&skill, 0, sizeof(skill));
	skill.name = demo_name;
	skill.description = demo_description;
	skill.file_path = demo_file;
	skill.base_dir = demo_dir;
	skills.items = &skill;
	skills.len = 1;
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&agent, base.data, "agent", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project, base.data, "project", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&config, project.data, ".pi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(agent.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(config.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, agent.data, "SYSTEM.md", &err), TAU_OK);
	write_text(path.data, "global system");
	TAU_CHECK_INT_EQ(tau_path_join(&path, config.data, "SYSTEM.md", &err), TAU_OK);
	write_text(path.data, "project system");
	TAU_CHECK_INT_EQ(tau_path_join(&path, config.data, "APPEND_SYSTEM.md", &err), TAU_OK);
	write_text(path.data, "project append");
	TAU_CHECK_INT_EQ(tau_path_join(&path, project.data, "AGENTS.md", &err), TAU_OK);
	write_text(path.data, "global rules");

	TAU_CHECK_INT_EQ(tau_prompt_file_load(project.data, agent.data, "SYSTEM.md", &system,
										  &found, &err),
					 TAU_OK);
	TAU_CHECK(found);
	TAU_CHECK_STR_EQ(system.data, "project system");
	TAU_CHECK_INT_EQ(tau_prompt_file_load_trusted(project.data, agent.data, "SYSTEM.md", false,
												  &system, &found, &err),
					 TAU_OK);
	TAU_CHECK(found);
	TAU_CHECK_STR_EQ(system.data, "global system");
	TAU_CHECK_INT_EQ(tau_prompt_file_load_trusted(project.data, agent.data, "SYSTEM.md", true,
												  &system, &found, &err),
					 TAU_OK);
	TAU_CHECK(found);
	TAU_CHECK_STR_EQ(system.data, "project system");
	TAU_CHECK_INT_EQ(tau_prompt_file_load(project.data, agent.data, "APPEND_SYSTEM.md",
										  &append, &found, &err),
					 TAU_OK);
	TAU_CHECK(found);
	TAU_CHECK_STR_EQ(append.data, "project append");
	TAU_CHECK_INT_EQ(tau_prompt_resolve_input("inline text", &input, &err), TAU_OK);
	TAU_CHECK_STR_EQ(input.data, "inline text");
	TAU_CHECK_INT_EQ(tau_path_join(&path, config.data, "SYSTEM.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_prompt_resolve_input(path.data, &input, &err), TAU_OK);
	TAU_CHECK_STR_EQ(input.data, "project system");

	tau_context_files_init(&files);
	TAU_CHECK_INT_EQ(tau_context_files_load(project.data, agent.data, &files, &err), TAU_OK);
	TAU_CHECK_INT_EQ(files.len, 1);
	tools[0] = (tau_agent_tool){.name = "read"};
	tools[1] = (tau_agent_tool){.name = "bash"};
	tools[2] = (tau_agent_tool){.name = "edit"};
	tools[3] = (tau_agent_tool){.name = "write"};
	TAU_CHECK_INT_EQ(tau_system_prompt_build(NULL, append.data, &files, &skills, tools, 4,
											"/tmp/project", &prompt, &err),
					 TAU_OK);
	TAU_CHECK(strstr(prompt.data, "expert coding assistant") != NULL);
	TAU_CHECK(strstr(prompt.data, "<tools>") != NULL);
	TAU_CHECK(strstr(prompt.data, "- read: Read file contents") != NULL);
	TAU_CHECK(strstr(prompt.data, "<rules>") != NULL);
	TAU_CHECK(strstr(prompt.data, "- Use bash for file operations") != NULL);
	TAU_CHECK(strstr(prompt.data, "<addendum>") != NULL);
	TAU_CHECK(strstr(prompt.data, "project append") != NULL);
	TAU_CHECK(strstr(prompt.data, "<project_context>") != NULL);
	TAU_CHECK(strstr(prompt.data, "global rules") != NULL);
	TAU_CHECK(strstr(prompt.data, "<skills>") != NULL);
	TAU_CHECK(strstr(prompt.data, "<name>demo</name>") != NULL);
	TAU_CHECK(strstr(prompt.data, "<cwd>") != NULL);
	TAU_CHECK(strstr(prompt.data, "/tmp/project") != NULL);
	TAU_CHECK_INT_EQ(tau_system_prompt_build("CUSTOM", NULL, NULL, NULL, tools, 4, "/tmp/project",
											&prompt, &err),
					 TAU_OK);
	TAU_CHECK(strstr(prompt.data, "CUSTOM") != NULL);
	TAU_CHECK(strstr(prompt.data, "<tools>") == NULL);
	TAU_CHECK(strstr(prompt.data, "<cwd>") != NULL);

	tau_context_files_free(&files);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, config.data, "APPEND_SYSTEM.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, agent.data, "SYSTEM.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, project.data, "AGENTS.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(path.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(config.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project.data), 0);
	TAU_CHECK_INT_EQ(rmdir(agent.data), 0);
	TAU_CHECK_INT_EQ(rmdir(base.data), 0);
	tau_str_free(&prompt);
	tau_str_free(&append);
	tau_str_free(&system);
	tau_str_free(&input);
	tau_str_free(&path);
	tau_str_free(&config);
	tau_str_free(&project);
	tau_str_free(&agent);
	tau_str_free(&base);
}

int main(void) {
	test_context_discovery();
	test_prompt_files_and_build();
	TAU_TEST_REPORT("test_resources");
}
