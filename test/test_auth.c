#include "ai/auth.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "test.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static void clear_env(void) {
	unsetenv("ANTHROPIC_API_KEY");
	unsetenv("OPENAI_API_KEY");
}

static void test_explicit(void) {
	tau_ai_auth auth;
	tau_err err;

	tau_ai_auth_init(&auth);
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve(&auth, "anthropic", "secret", &err), TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "secret");
	TAU_CHECK_STR_EQ(auth.source, "explicit");
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve(&auth, "openai", "other", &err), TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "other");
	TAU_CHECK_STR_EQ(auth.source, "explicit");
	tau_ai_auth_free(&auth);
	TAU_CHECK(auth.api_key == NULL);
	TAU_CHECK(auth.source == NULL);
}

static void test_env(void) {
	tau_ai_auth auth;
	tau_err err;

	clear_env();
	tau_ai_auth_init(&auth);
	TAU_CHECK_INT_EQ(setenv("ANTHROPIC_API_KEY", "env-anthropic", 1), 0);
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve(&auth, "anthropic", NULL, &err), TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "env-anthropic");
	TAU_CHECK_STR_EQ(auth.source, "ANTHROPIC_API_KEY");

	TAU_CHECK_INT_EQ(tau_ai_auth_resolve(&auth, "anthropic", "override", &err), TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "override");
	TAU_CHECK_STR_EQ(auth.source, "explicit");

	TAU_CHECK_INT_EQ(tau_ai_auth_resolve(&auth, "anthropic", "", &err), TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "env-anthropic");

	TAU_CHECK_INT_EQ(setenv("OPENAI_API_KEY", "env-openai", 1), 0);
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve(&auth, "openai", NULL, &err), TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "env-openai");
	TAU_CHECK_STR_EQ(auth.source, "OPENAI_API_KEY");
	tau_ai_auth_free(&auth);
	clear_env();
}

static void test_missing(void) {
	tau_ai_auth auth;
	tau_err err;

	clear_env();
	tau_ai_auth_init(&auth);
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve(&auth, "anthropic", NULL, &err), TAU_ERR_STATE);
	TAU_CHECK(auth.api_key == NULL);
	TAU_CHECK(auth.source == NULL);
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve(&auth, "unknown-provider", NULL, &err), TAU_ERR_STATE);
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve(&auth, "unknown-provider", "explicit", &err), TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "explicit");
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve(NULL, "x", NULL, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve(&auth, NULL, NULL, &err), TAU_ERR_INVALID);
	tau_ai_auth_free(&auth);
}

static void test_env_names(void) {
	TAU_CHECK_STR_EQ(tau_ai_auth_env_name("anthropic"), "ANTHROPIC_API_KEY");
	TAU_CHECK_STR_EQ(tau_ai_auth_env_name("openai"), "OPENAI_API_KEY");
	TAU_CHECK_STR_EQ(tau_ai_auth_env_name("openrouter"), "OPENROUTER_API_KEY");
	TAU_CHECK(tau_ai_auth_env_name("unknown") == NULL);
	TAU_CHECK(tau_ai_auth_env_name(NULL) == NULL);
}

static void test_file_resolution(void) {
	static const char json[] =
		"{\"anthropic\":{\"type\":\"api_key\",\"key\":\"file-anthropic\"}}";
	tau_str dir;
	tau_str path;
	tau_ai_auth auth;
	tau_err err;

	tau_str_init(&dir);
	tau_str_init(&path);
	tau_ai_auth_init(&auth);
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, tau_str_cstr(&dir), "auth.json", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_fs_write_file(tau_str_cstr(&path), json, sizeof(json) - 1, &err),
					 TAU_OK);
	clear_env();
	TAU_CHECK_INT_EQ(setenv("ANTHROPIC_API_KEY", "env-anthropic", 1), 0);
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve_with_file(&auth, "anthropic", NULL,
												   tau_str_cstr(&path), &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "file-anthropic");
	TAU_CHECK_STR_EQ(auth.source, tau_str_cstr(&path));
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve_with_file(&auth, "anthropic", "explicit",
												   tau_str_cstr(&path), &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "explicit");
	TAU_CHECK_STR_EQ(auth.source, "explicit");
	unsetenv("ANTHROPIC_API_KEY");
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve_with_file(&auth, "anthropic", NULL,
												   tau_str_cstr(&path), &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "file-anthropic");
	TAU_CHECK_INT_EQ(tau_fs_remove_file(tau_str_cstr(&path), &err), TAU_OK);
	TAU_CHECK_INT_EQ(setenv("ANTHROPIC_API_KEY", "env-anthropic", 1), 0);
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve_with_file(&auth, "anthropic", NULL,
												   tau_str_cstr(&path), &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "env-anthropic");
	clear_env();
	TAU_CHECK_INT_EQ(rmdir(tau_str_cstr(&dir)), 0);
	tau_ai_auth_free(&auth);
	tau_str_free(&path);
	tau_str_free(&dir);
}

static void test_store(void) {
	tau_str dir;
	tau_str private_dir;
	tau_str path;
	tau_ai_auth auth;
	tau_err err;
	struct stat st;

	tau_str_init(&dir);
	tau_str_init(&private_dir);
	tau_str_init(&path);
	tau_ai_auth_init(&auth);
	clear_env();
	TAU_CHECK_INT_EQ(tau_fs_temp_dir(&dir, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&private_dir, tau_str_cstr(&dir), "private", &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_path_join(&path, tau_str_cstr(&private_dir), "auth.json", &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_ai_auth_store_key(tau_str_cstr(&path), "anthropic", "file-key",
										   &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(stat(tau_str_cstr(&private_dir), &st), 0);
	TAU_CHECK_INT_EQ(st.st_mode & 0777, 0700);
	TAU_CHECK_INT_EQ(stat(tau_str_cstr(&path), &st), 0);
	TAU_CHECK_INT_EQ(st.st_mode & 0777, 0600);
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve_with_file(&auth, "anthropic", NULL,
												   tau_str_cstr(&path), &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "file-key");
	TAU_CHECK_STR_EQ(auth.source, tau_str_cstr(&path));
	TAU_CHECK_INT_EQ(tau_ai_auth_store_key(tau_str_cstr(&path), "openai", "openai-key", &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve_with_file(&auth, "anthropic", NULL,
												   tau_str_cstr(&path), &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "file-key");
	TAU_CHECK_INT_EQ(tau_ai_auth_resolve_with_file(&auth, "openai", NULL, tau_str_cstr(&path),
												   &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(auth.api_key, "openai-key");
	TAU_CHECK_INT_EQ(tau_ai_auth_store_key(tau_str_cstr(&path), "openai", "", &err),
					 TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_fs_remove_file(tau_str_cstr(&path), &err), TAU_OK);
	TAU_CHECK_INT_EQ(rmdir(tau_str_cstr(&private_dir)), 0);
	TAU_CHECK_INT_EQ(rmdir(tau_str_cstr(&dir)), 0);
	tau_ai_auth_free(&auth);
	tau_str_free(&path);
	tau_str_free(&private_dir);
	tau_str_free(&dir);
}

int main(void) {
	test_explicit();
	test_env();
	test_missing();
	test_env_names();
	test_file_resolution();
	test_store();
	TAU_TEST_REPORT("test_auth");
}
