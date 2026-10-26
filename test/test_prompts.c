#include "coding/prompts.h"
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

static void write_bytes(const char *path, const char *data, size_t len) {
	tau_err err;

	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_fs_write_file(path, data, len, &err), TAU_OK);
}

static void join_path(tau_str *out, const char *a, const char *b) {
	tau_err err;

	tau_str_init(out);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_path_join(out, a, b, &err), TAU_OK);
}

static const tau_prompt_template *find_template(const tau_prompt_templates *templates,
												const char *name) {
	size_t i;

	for (i = 0; i < templates->len; i++) {
		if (strcmp(templates->items[i].name, name) == 0) {
			return &templates->items[i];
		}
	}
	return NULL;
}

static void check_expand(const tau_prompt_templates *templates, const char *input,
						 const char *expected, bool expected_expanded) {
	tau_str out;
	bool expanded = false;
	tau_err err;

	tau_str_init(&out);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_prompt_expand(input, templates, &out, &expanded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(expanded, expected_expanded);
	if (expected_expanded) {
		TAU_CHECK_STR_EQ(out.data, expected);
	} else {
		TAU_CHECK_INT_EQ(out.len, 0);
	}
	tau_str_free(&out);
}

static void test_load_and_expand(void) {
	tau_str base;
	tau_str agent;
	tau_str project;
	tau_str agent_prompts;
	tau_str project_pi;
	tau_str project_prompts;
	tau_str ignored_dir;
	tau_str explicit_dir;
	tau_str global;
	tau_str project_template;
	tau_str ignored;
	tau_str duplicate_global;
	tau_str duplicate_project;
	tau_str crlf;
	tau_str subs;
	tau_str args;
	tau_str extra;
	tau_str other;
	tau_str notes;
	const char *paths[2];
	tau_prompt_templates templates;
	tau_prompt_templates explicit_only;
	tau_prompt_templates missing_only;
	const tau_prompt_template *template;
	tau_err err;

	tau_str_init(&base);
	tau_str_init(&agent);
	tau_str_init(&project);
	tau_str_init(&agent_prompts);
	tau_str_init(&project_pi);
	tau_str_init(&project_prompts);
	tau_str_init(&ignored_dir);
	tau_str_init(&explicit_dir);
	tau_str_init(&global);
	tau_str_init(&project_template);
	tau_str_init(&ignored);
	tau_str_init(&duplicate_global);
	tau_str_init(&duplicate_project);
	tau_str_init(&crlf);
	tau_str_init(&subs);
	tau_str_init(&args);
	tau_str_init(&extra);
	tau_str_init(&other);
	tau_str_init(&notes);
	tau_prompt_templates_init(&templates);
	tau_prompt_templates_init(&explicit_only);
	tau_prompt_templates_init(&missing_only);
	tau_err_clear(&err);

	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&agent, base.data, "agent", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project, base.data, "project", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&agent_prompts, agent.data, "prompts", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project_pi, project.data, ".pi", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project_prompts, project_pi.data, "prompts", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&ignored_dir, project_prompts.data, "sub", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&explicit_dir, base.data, "explicit", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(agent_prompts.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(project_prompts.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(ignored_dir.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(explicit_dir.data, &err), TAU_OK);

	TAU_CHECK_INT_EQ(tau_path_join(&global, agent_prompts.data, "global.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&project_template, project_prompts.data, "project.md",
								   &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&ignored, ignored_dir.data, "ignored.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&duplicate_global, agent_prompts.data, "dup.md", &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&duplicate_project, project_prompts.data, "dup.md", &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&crlf, agent_prompts.data, "crlf.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&subs, agent_prompts.data, "subs.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&args, agent_prompts.data, "args.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&extra, base.data, "extra.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&other, explicit_dir.data, "other.md", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&notes, explicit_dir.data, "notes.txt", &err), TAU_OK);

	write_text(global.data,
			   "---\ndescription: Global template\nargument-hint: <name>\n---\nGlobal $1\n");
	write_text(project_template.data, "# Project\nProject $@\n");
	write_text(ignored.data, "Ignored $1\n");
	write_text(duplicate_global.data, "global dup $1\n");
	write_text(duplicate_project.data, "project dup $1\n");
	write_bytes(crlf.data,
				"\xEF\xBB\xBF"
				"---\r\ndescription: \"CRLF template\"\r\nargument-hint: <x>\r\n---\r\n"
				"Body $1\r\n",
				strlen("\xEF\xBB\xBF"
					   "---\r\ndescription: \"CRLF template\"\r\nargument-hint: <x>\r\n---\r\n"
					   "Body $1\r\n"));
	write_text(subs.data,
			   "[$1][$2][$@][$ARGUMENTS][${1:-x}][${2:-y}][${@:-z}]"
			   "[${ARGUMENTS:-w}][${@:2}][${@:2:1}]\n");
	write_text(args.data, "$1|$2\n");
	write_text(extra.data, "Extra $1\n");
	write_text(other.data, "Other $@\n");
	write_text(notes.data, "Not a template\n");

	paths[0] = extra.data;
	paths[1] = explicit_dir.data;
	TAU_CHECK_INT_EQ(tau_prompt_templates_load(project.data, agent.data, paths, 2, true,
												&templates, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(templates.len, 9);

	template = find_template(&templates, "global");
	TAU_CHECK(template != NULL);
	if (template != NULL) {
		TAU_CHECK_STR_EQ(template->description, "Global template");
		TAU_CHECK_STR_EQ(template->argument_hint, "<name>");
		TAU_CHECK_STR_EQ(template->content, "Global $1");
	}
	template = find_template(&templates, "project");
	TAU_CHECK(template != NULL);
	if (template != NULL) {
		TAU_CHECK_STR_EQ(template->description, "# Project");
		TAU_CHECK_STR_EQ(template->content, "# Project\nProject $@");
		TAU_CHECK(template->argument_hint == NULL);
	}
	template = find_template(&templates, "dup");
	TAU_CHECK(template != NULL);
	if (template != NULL) {
		TAU_CHECK_STR_EQ(template->content, "global dup $1");
	}
	template = find_template(&templates, "crlf");
	TAU_CHECK(template != NULL);
	if (template != NULL) {
		TAU_CHECK_STR_EQ(template->description, "CRLF template");
		TAU_CHECK_STR_EQ(template->argument_hint, "<x>");
		TAU_CHECK_STR_EQ(template->content, "Body $1");
	}
	template = find_template(&templates, "extra");
	TAU_CHECK(template != NULL);
	if (template != NULL) {
		TAU_CHECK_STR_EQ(template->content, "Extra $1");
	}
	template = find_template(&templates, "other");
	TAU_CHECK(template != NULL);
	if (template != NULL) {
		TAU_CHECK_STR_EQ(template->content, "Other $@");
	}
	TAU_CHECK(find_template(&templates, "ignored") == NULL);
	TAU_CHECK(find_template(&templates, "notes") == NULL);

	check_expand(&templates, "/global one two", "Global one", true);
	check_expand(&templates, "/project one \"two three\"",
				 "# Project\nProject one two three", true);
	check_expand(&templates, "/subs alpha \"beta gamma\"",
				 "[alpha][beta gamma][alpha beta gamma][alpha beta gamma][alpha][beta gamma]"
				 "[alpha beta gamma][alpha beta gamma][beta gamma][beta gamma]",
				 true);
	check_expand(&templates, "/subs", "[][][][][x][y][z][w][][]", true);
	check_expand(&templates, "/args \"\" ''", "|", true);
	check_expand(&templates, "/args \"a b\" c", "a b|c", true);
	check_expand(&templates, "/args a b c", "a|b", true);
	check_expand(&templates, "/extra $2", "Extra $2", true);
	check_expand(&templates, "/crlf yes", "Body yes", true);
	check_expand(&templates, "/dup x", "global dup x", true);
	check_expand(&templates, "/global", "Global ", true);
	check_expand(&templates, "/missing x", "", false);
	check_expand(&templates, "hello /global x", "", false);
	check_expand(&templates, "/", "", false);

	paths[0] = extra.data;
	TAU_CHECK_INT_EQ(tau_prompt_templates_load(project.data, agent.data, paths, 1, false,
												&explicit_only, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(explicit_only.len, 1);
	template = find_template(&explicit_only, "extra");
	TAU_CHECK(template != NULL);
	TAU_CHECK(find_template(&explicit_only, "global") == NULL);

	paths[0] = notes.data;
	TAU_CHECK_INT_EQ(tau_prompt_templates_load(project.data, agent.data, paths, 1, false,
												&missing_only, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(missing_only.len, 0);

	tau_prompt_templates_free(&missing_only);
	tau_prompt_templates_free(&explicit_only);
	tau_prompt_templates_free(&templates);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(global.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(project_template.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(ignored.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(duplicate_global.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(duplicate_project.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(crlf.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(subs.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(args.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(extra.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(other.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(notes.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(ignored_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project_prompts.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project_pi.data), 0);
	TAU_CHECK_INT_EQ(rmdir(explicit_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(agent_prompts.data), 0);
	TAU_CHECK_INT_EQ(rmdir(agent.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project.data), 0);
	TAU_CHECK_INT_EQ(rmdir(base.data), 0);
	tau_str_free(&notes);
	tau_str_free(&other);
	tau_str_free(&extra);
	tau_str_free(&args);
	tau_str_free(&subs);
	tau_str_free(&crlf);
	tau_str_free(&duplicate_project);
	tau_str_free(&duplicate_global);
	tau_str_free(&ignored);
	tau_str_free(&project_template);
	tau_str_free(&global);
	tau_str_free(&explicit_dir);
	tau_str_free(&ignored_dir);
	tau_str_free(&project_prompts);
	tau_str_free(&project_pi);
	tau_str_free(&agent_prompts);
	tau_str_free(&project);
	tau_str_free(&agent);
	tau_str_free(&base);
}

static void test_trusted_load(void) {
	tau_str base;
	tau_str agent;
	tau_str project;
	tau_str agent_prompts;
	tau_str project_pi;
	tau_str project_prompts;
	tau_str global_file;
	tau_str project_file;
	const char *explicit_paths[1];
	tau_prompt_templates templates;
	tau_err err;

	tau_str_init(&base);
	tau_str_init(&agent);
	tau_str_init(&project);
	tau_str_init(&agent_prompts);
	tau_str_init(&project_pi);
	tau_str_init(&project_prompts);
	tau_str_init(&global_file);
	tau_str_init(&project_file);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	join_path(&agent, base.data, "agent");
	join_path(&project, base.data, "project");
	join_path(&agent_prompts, agent.data, "prompts");
	join_path(&project_pi, project.data, ".pi");
	join_path(&project_prompts, project_pi.data, "prompts");
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(agent_prompts.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(project_prompts.data, &err), TAU_OK);
	join_path(&global_file, agent_prompts.data, "global.md");
	join_path(&project_file, project_prompts.data, "project.md");
	write_text(global_file.data, "Global $1\n");
	write_text(project_file.data, "Project $1\n");

	tau_prompt_templates_init(&templates);
	TAU_CHECK_INT_EQ(tau_prompt_templates_load_trusted(project.data, agent.data, NULL, 0,
												   true, false, &templates, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(templates.len, 1);
	TAU_CHECK(find_template(&templates, "global") != NULL);
	TAU_CHECK(find_template(&templates, "project") == NULL);
	tau_prompt_templates_free(&templates);

	tau_prompt_templates_init(&templates);
	TAU_CHECK_INT_EQ(tau_prompt_templates_load_trusted(project.data, agent.data, NULL, 0,
												   true, true, &templates, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(templates.len, 2);
	TAU_CHECK(find_template(&templates, "global") != NULL);
	TAU_CHECK(find_template(&templates, "project") != NULL);
	tau_prompt_templates_free(&templates);

	explicit_paths[0] = project_file.data;
	tau_prompt_templates_init(&templates);
	TAU_CHECK_INT_EQ(tau_prompt_templates_load_trusted(project.data, agent.data, explicit_paths,
												   1, false, false, &templates, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(templates.len, 1);
	TAU_CHECK(find_template(&templates, "project") != NULL);
	tau_prompt_templates_free(&templates);

	TAU_CHECK_INT_EQ(tau_fs_remove_file(project_file.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(global_file.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(project_prompts.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project_pi.data), 0);
	TAU_CHECK_INT_EQ(rmdir(agent_prompts.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project.data), 0);
	TAU_CHECK_INT_EQ(rmdir(agent.data), 0);
	TAU_CHECK_INT_EQ(rmdir(base.data), 0);
	tau_str_free(&project_file);
	tau_str_free(&global_file);
	tau_str_free(&project_prompts);
	tau_str_free(&project_pi);
	tau_str_free(&agent_prompts);
	tau_str_free(&project);
	tau_str_free(&agent);
	tau_str_free(&base);
}

int main(void) {
	test_load_and_expand();
	test_trusted_load();
	TAU_TEST_REPORT("test_prompts");
}
