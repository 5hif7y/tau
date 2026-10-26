#include "coding/skills.h"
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

static const tau_skill *find_skill(const tau_skills *skills, const char *name) {
	size_t i;

	for (i = 0; i < skills->len; i++) {
		if (strcmp(skills->items[i].name, name) == 0) {
			return &skills->items[i];
		}
	}
	return NULL;
}

static tau_skill *find_skill_mut(tau_skills *skills, const char *name) {
	size_t i;

	for (i = 0; i < skills->len; i++) {
		if (strcmp(skills->items[i].name, name) == 0) {
			return &skills->items[i];
		}
	}
	return NULL;
}

static void check_expand(const tau_skills *skills, const char *input, bool expected,
						 const char *needle) {
	tau_str out;
	bool expanded = false;
	tau_err err;

	tau_str_init(&out);
	tau_err_clear(&err);
	TAU_CHECK_INT_EQ(tau_skill_expand(input, skills, &out, &expanded, &err), TAU_OK);
	TAU_CHECK_INT_EQ(expanded, expected);
	if (expected) {
		TAU_CHECK(out.data != NULL);
		if (out.data != NULL) {
			TAU_CHECK(strstr(out.data, needle) != NULL);
		}
	} else {
		TAU_CHECK_INT_EQ(out.len, 0);
	}
	tau_str_free(&out);
}

static void test_load_format_expand(void) {
	tau_str base;
	tau_str agent;
	tau_str project;
	tau_str agent_skills;
	tau_str project_pi;
	tau_str project_skills;
	tau_str explicit_dir;
	tau_str review_dir;
	tau_str nested_dir;
	tau_str deep_dir;
	tau_str hidden_dir;
	tau_str dot_dir;
	tau_str node_dir;
	tau_str pkg_dir;
	tau_str crlf_dir;
	tau_str deploy_dir;
	tau_str project_review_dir;
	tau_str pack_dir;
	tau_str review;
	tau_str simple;
	tau_str nested;
	tau_str deep;
	tau_str hidden;
	tau_str dot_hidden;
	tau_str node_skill;
	tau_str crlf;
	tau_str missing;
	tau_str deploy;
	tau_str project_review;
	tau_str project_extra;
	tau_str extra;
	tau_str pack;
	tau_str direct;
	tau_str ignored;
	const char *paths[2];
	tau_skills skills;
	tau_skills explicit_only;
	tau_skills explicit_dir_only;
	tau_skills missing_only;
	tau_skills only_hidden;
	tau_skills empty;
	tau_str prompt;
	const tau_skill *skill;
	tau_err err;

	tau_str_init(&base);
	tau_str_init(&agent);
	tau_str_init(&project);
	tau_str_init(&agent_skills);
	tau_str_init(&project_pi);
	tau_str_init(&project_skills);
	tau_str_init(&explicit_dir);
	tau_str_init(&review_dir);
	tau_str_init(&nested_dir);
	tau_str_init(&deep_dir);
	tau_str_init(&hidden_dir);
	tau_str_init(&dot_dir);
	tau_str_init(&node_dir);
	tau_str_init(&pkg_dir);
	tau_str_init(&crlf_dir);
	tau_str_init(&deploy_dir);
	tau_str_init(&project_review_dir);
	tau_str_init(&pack_dir);
	tau_str_init(&review);
	tau_str_init(&simple);
	tau_str_init(&nested);
	tau_str_init(&deep);
	tau_str_init(&hidden);
	tau_str_init(&dot_hidden);
	tau_str_init(&node_skill);
	tau_str_init(&crlf);
	tau_str_init(&missing);
	tau_str_init(&deploy);
	tau_str_init(&project_review);
	tau_str_init(&project_extra);
	tau_str_init(&extra);
	tau_str_init(&pack);
	tau_str_init(&direct);
	tau_str_init(&ignored);
	tau_str_init(&prompt);
	tau_skills_init(&skills);
	tau_skills_init(&explicit_only);
	tau_skills_init(&explicit_dir_only);
	tau_skills_init(&missing_only);
	tau_skills_init(&empty);
	tau_err_clear(&err);

	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	join_path(&agent, base.data, "agent");
	join_path(&project, base.data, "project");
	join_path(&agent_skills, agent.data, "skills");
	join_path(&project_pi, project.data, ".pi");
	join_path(&project_skills, project_pi.data, "skills");
	join_path(&explicit_dir, base.data, "explicit");
	join_path(&review_dir, agent_skills.data, "review");
	join_path(&nested_dir, agent_skills.data, "nested");
	join_path(&deep_dir, nested_dir.data, "deep");
	join_path(&hidden_dir, agent_skills.data, "hidden");
	join_path(&dot_dir, agent_skills.data, ".hidden");
	join_path(&node_dir, agent_skills.data, "node_modules");
	join_path(&pkg_dir, node_dir.data, "pkg");
	join_path(&crlf_dir, agent_skills.data, "crlf");
	join_path(&deploy_dir, project_skills.data, "deploy");
	join_path(&project_review_dir, project_skills.data, "review");
	join_path(&pack_dir, explicit_dir.data, "pack");
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(review_dir.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(deep_dir.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(hidden_dir.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(dot_dir.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(pkg_dir.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(crlf_dir.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(deploy_dir.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(project_review_dir.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(pack_dir.data, &err), TAU_OK);

	join_path(&review, review_dir.data, "SKILL.md");
	join_path(&simple, agent_skills.data, "simple.md");
	join_path(&nested, nested_dir.data, "README.md");
	join_path(&deep, deep_dir.data, "SKILL.md");
	join_path(&hidden, hidden_dir.data, "SKILL.md");
	join_path(&dot_hidden, dot_dir.data, "SKILL.md");
	join_path(&node_skill, pkg_dir.data, "SKILL.md");
	join_path(&crlf, crlf_dir.data, "SKILL.md");
	join_path(&missing, agent_skills.data, "missing.md");
	join_path(&deploy, deploy_dir.data, "SKILL.md");
	join_path(&project_review, project_review_dir.data, "SKILL.md");
	join_path(&project_extra, project_skills.data, "project-extra.md");
	join_path(&extra, explicit_dir.data, "extra.md");
	join_path(&pack, pack_dir.data, "SKILL.md");
	join_path(&direct, explicit_dir.data, "direct.md");
	join_path(&ignored, explicit_dir.data, "ignored.txt");

	write_text(review.data,
			   "---\nname: review\ndescription: Review <code> & \"quotes\"\n---\n"
			   "Review body\n");
	write_text(simple.data, "---\ndescription: Simple skill\n---\nSimple body\n");
	write_text(nested.data, "---\nname: nested\ndescription: Nested skill\n---\nNested body\n");
	write_text(deep.data, "---\nname: deep\ndescription: Deep skill\n---\nDeep body\n");
	write_text(hidden.data,
			   "---\nname: hidden\ndescription: Hidden skill\n"
			   "disable-model-invocation: true\n---\nHidden body\n");
	write_text(dot_hidden.data,
			   "---\nname: hidden-dir\ndescription: Hidden dir\n---\nDot body\n");
	write_text(node_skill.data,
			   "---\nname: pkg\ndescription: Node package\n---\nNode body\n");
	write_bytes(crlf.data,
				"\xEF\xBB\xBF"
				"---\r\nname: crlf\r\ndescription: CRLF skill\r\n---\r\nCRLF body\r\n",
				strlen("\xEF\xBB\xBF"
					   "---\r\nname: crlf\r\ndescription: CRLF skill\r\n---\r\nCRLF body\r\n"));
	write_text(missing.data, "No frontmatter here\n");
	write_text(deploy.data, "---\nname: deploy\ndescription: Deploy skill\n---\nDeploy body\n");
	write_text(project_review.data,
			   "---\nname: review\ndescription: Project review\n---\nProject review body\n");
	write_text(project_extra.data,
			   "---\nname: project-extra\ndescription: Project extra\n---\n"
			   "Project extra body\n");
	write_text(extra.data, "---\nname: extra\ndescription: Extra skill\n---\nExtra body\n");
	write_text(pack.data, "---\nname: pack\ndescription: Pack skill\n---\nPack body\n");
	write_text(direct.data, "---\nname: direct\ndescription: Direct skill\n---\nDirect body\n");
	write_text(ignored.data, "not a skill\n");

	paths[0] = extra.data;
	paths[1] = explicit_dir.data;
	TAU_CHECK_INT_EQ(tau_skills_load(project.data, agent.data, paths, 2, true, &skills, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(skills.len, 11);

	skill = find_skill(&skills, "review");
	TAU_CHECK(skill != NULL);
	if (skill != NULL) {
		TAU_CHECK_STR_EQ(skill->description, "Review <code> & \"quotes\"");
		TAU_CHECK(strstr(skill->file_path, "/agent/") != NULL);
		TAU_CHECK(!skill->disable_model_invocation);
	}
	skill = find_skill(&skills, "skills");
	TAU_CHECK(skill != NULL);
	if (skill != NULL) {
		TAU_CHECK_STR_EQ(skill->description, "Simple skill");
		TAU_CHECK(strstr(skill->file_path, "simple.md") != NULL);
		TAU_CHECK_STR_EQ(skill->base_dir, agent_skills.data);
	}
	skill = find_skill(&skills, "nested");
	TAU_CHECK(skill != NULL);
	skill = find_skill(&skills, "deep");
	TAU_CHECK(skill != NULL);
	skill = find_skill(&skills, "hidden");
	TAU_CHECK(skill != NULL);
	if (skill != NULL) {
		TAU_CHECK(skill->disable_model_invocation);
	}
	skill = find_skill(&skills, "crlf");
	TAU_CHECK(skill != NULL);
	if (skill != NULL) {
		TAU_CHECK_STR_EQ(skill->description, "CRLF skill");
	}
	skill = find_skill(&skills, "deploy");
	TAU_CHECK(skill != NULL);
	skill = find_skill(&skills, "project-extra");
	TAU_CHECK(skill != NULL);
	skill = find_skill(&skills, "extra");
	TAU_CHECK(skill != NULL);
	skill = find_skill(&skills, "pack");
	TAU_CHECK(skill != NULL);
	skill = find_skill(&skills, "direct");
	TAU_CHECK(skill != NULL);
	TAU_CHECK(find_skill(&skills, "missing") == NULL);
	TAU_CHECK(find_skill(&skills, "hidden-dir") == NULL);
	TAU_CHECK(find_skill(&skills, "pkg") == NULL);

	TAU_CHECK_INT_EQ(tau_skills_format_prompt(&skills, "read", &prompt, &err), TAU_OK);
	TAU_CHECK(strstr(prompt.data, "<available_skills>") != NULL);
	TAU_CHECK(strstr(prompt.data, "Use the read tool") != NULL);
	TAU_CHECK(strstr(prompt.data, "<name>review</name>") != NULL);
	TAU_CHECK(strstr(prompt.data, "Review &lt;code&gt; &amp; &quot;quotes&quot;") != NULL);
	TAU_CHECK(strstr(prompt.data, "<name>hidden</name>") == NULL);
	TAU_CHECK(strstr(prompt.data, "<name>crlf</name>") != NULL);
	TAU_CHECK(strstr(prompt.data, "</available_skills>") != NULL);

	TAU_CHECK_INT_EQ(tau_skills_format_prompt(&skills, "bash", &prompt, &err), TAU_OK);
	TAU_CHECK(strstr(prompt.data, "Use bash") != NULL);
	TAU_CHECK_INT_EQ(tau_skills_format_prompt(&skills, NULL, &prompt, &err), TAU_OK);
	TAU_CHECK(strstr(prompt.data, "Load a skill's file") != NULL);

	only_hidden.items = find_skill_mut(&skills, "hidden");
	only_hidden.len = 1;
	TAU_CHECK_INT_EQ(tau_skills_format_prompt(&only_hidden, "read", &prompt, &err), TAU_OK);
	TAU_CHECK_INT_EQ(prompt.len, 0);
	TAU_CHECK_INT_EQ(tau_skills_format_prompt(&empty, "read", &prompt, &err), TAU_OK);
	TAU_CHECK_INT_EQ(prompt.len, 0);

	check_expand(&skills, "/skill:review", true, "<skill name=\"review\" location=\"");
	check_expand(&skills, "/skill:review", true, "Review body\n</skill>");
	check_expand(&skills, "/skill:review", true, "References are relative to ");
	check_expand(&skills, "/skill:review  one two  ", true, "\n\none two");
	check_expand(&skills, "/skill:hidden", true, "Hidden body");
	check_expand(&skills, "/skill:crlf", true, "CRLF body");
	check_expand(&skills, "/skill:missing x", false, NULL);
	check_expand(&skills, "/skill:", false, NULL);
	check_expand(&skills, "text /skill:review", false, NULL);

	paths[0] = extra.data;
	TAU_CHECK_INT_EQ(tau_skills_load(project.data, agent.data, paths, 1, false,
									 &explicit_only, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(explicit_only.len, 1);
	TAU_CHECK(find_skill(&explicit_only, "extra") != NULL);
	TAU_CHECK(find_skill(&explicit_only, "review") == NULL);

	paths[0] = explicit_dir.data;
	TAU_CHECK_INT_EQ(tau_skills_load(project.data, agent.data, paths, 1, false,
									 &explicit_dir_only, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(explicit_dir_only.len, 3);

	paths[0] = ignored.data;
	TAU_CHECK_INT_EQ(tau_skills_load(project.data, agent.data, paths, 1, false,
									 &missing_only, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(missing_only.len, 0);

	tau_skills_free(&missing_only);
	tau_skills_free(&explicit_dir_only);
	tau_skills_free(&explicit_only);
	tau_skills_free(&skills);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(review.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(simple.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(nested.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(deep.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(hidden.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(dot_hidden.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(node_skill.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(crlf.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(missing.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(deploy.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(project_review.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(project_extra.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(extra.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(pack.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(direct.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(ignored.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(deep_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(nested_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(review_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(hidden_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(dot_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(pkg_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(node_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(crlf_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(agent_skills.data), 0);
	TAU_CHECK_INT_EQ(rmdir(agent.data), 0);
	TAU_CHECK_INT_EQ(rmdir(deploy_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project_review_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project_skills.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project_pi.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project.data), 0);
	TAU_CHECK_INT_EQ(rmdir(pack_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(explicit_dir.data), 0);
	TAU_CHECK_INT_EQ(rmdir(base.data), 0);

	tau_str_free(&prompt);
	tau_str_free(&ignored);
	tau_str_free(&direct);
	tau_str_free(&pack);
	tau_str_free(&extra);
	tau_str_free(&project_extra);
	tau_str_free(&project_review);
	tau_str_free(&deploy);
	tau_str_free(&missing);
	tau_str_free(&crlf);
	tau_str_free(&hidden);
	tau_str_free(&dot_hidden);
	tau_str_free(&node_skill);
	tau_str_free(&deep);
	tau_str_free(&nested);
	tau_str_free(&simple);
	tau_str_free(&review);
	tau_str_free(&pack_dir);
	tau_str_free(&project_review_dir);
	tau_str_free(&deploy_dir);
	tau_str_free(&crlf_dir);
	tau_str_free(&pkg_dir);
	tau_str_free(&node_dir);
	tau_str_free(&hidden_dir);
	tau_str_free(&dot_dir);
	tau_str_free(&deep_dir);
	tau_str_free(&nested_dir);
	tau_str_free(&review_dir);
	tau_str_free(&explicit_dir);
	tau_str_free(&project_skills);
	tau_str_free(&project_pi);
	tau_str_free(&agent_skills);
	tau_str_free(&project);
	tau_str_free(&agent);
	tau_str_free(&base);
}

static void test_trusted_load(void) {
	tau_str base;
	tau_str agent;
	tau_str project;
	tau_str agent_skills;
	tau_str project_pi;
	tau_str project_skills;
	tau_str global_file;
	tau_str project_file;
	const char *explicit_paths[1];
	tau_skills skills;
	tau_err err;

	tau_str_init(&base);
	tau_str_init(&agent);
	tau_str_init(&project);
	tau_str_init(&agent_skills);
	tau_str_init(&project_pi);
	tau_str_init(&project_skills);
	tau_str_init(&global_file);
	tau_str_init(&project_file);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&base, &err), TAU_OK);
	join_path(&agent, base.data, "agent");
	join_path(&project, base.data, "project");
	join_path(&agent_skills, agent.data, "skills");
	join_path(&project_pi, project.data, ".pi");
	join_path(&project_skills, project_pi.data, "skills");
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(agent_skills.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_mkdir_p(project_skills.data, &err), TAU_OK);
	join_path(&global_file, agent_skills.data, "SKILL.md");
	join_path(&project_file, project_skills.data, "SKILL.md");
	write_text(global_file.data,
			   "---\nname: global\ndescription: Global skill.\n---\nGlobal body\n");
	write_text(project_file.data,
			   "---\nname: project\ndescription: Project skill.\n---\nProject body\n");

	tau_skills_init(&skills);
	TAU_CHECK_INT_EQ(tau_skills_load_trusted(project.data, agent.data, NULL, 0, true, false,
										 &skills, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(skills.len, 1);
	TAU_CHECK(find_skill(&skills, "global") != NULL);
	TAU_CHECK(find_skill(&skills, "project") == NULL);
	tau_skills_free(&skills);

	tau_skills_init(&skills);
	TAU_CHECK_INT_EQ(tau_skills_load_trusted(project.data, agent.data, NULL, 0, true, true,
										 &skills, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(skills.len, 2);
	TAU_CHECK(find_skill(&skills, "global") != NULL);
	TAU_CHECK(find_skill(&skills, "project") != NULL);
	tau_skills_free(&skills);

	explicit_paths[0] = project_file.data;
	tau_skills_init(&skills);
	TAU_CHECK_INT_EQ(tau_skills_load_trusted(project.data, agent.data, explicit_paths, 1,
										 false, false, &skills, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(skills.len, 1);
	TAU_CHECK(find_skill(&skills, "project") != NULL);
	tau_skills_free(&skills);

	TAU_CHECK_INT_EQ(tau_fs_remove_file(project_file.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(global_file.data, &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(project_skills.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project_pi.data), 0);
	TAU_CHECK_INT_EQ(rmdir(agent_skills.data), 0);
	TAU_CHECK_INT_EQ(rmdir(project.data), 0);
	TAU_CHECK_INT_EQ(rmdir(agent.data), 0);
	TAU_CHECK_INT_EQ(rmdir(base.data), 0);
	tau_str_free(&project_file);
	tau_str_free(&global_file);
	tau_str_free(&project_skills);
	tau_str_free(&project_pi);
	tau_str_free(&agent_skills);
	tau_str_free(&project);
	tau_str_free(&agent);
	tau_str_free(&base);
}

int main(void) {
	test_load_format_expand();
	test_trusted_load();
	TAU_TEST_REPORT("test_skills");
}
