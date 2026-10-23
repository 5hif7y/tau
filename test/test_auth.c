#include "ai/auth.h"
#include "test.h"

#include <stdlib.h>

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

int main(void) {
	test_explicit();
	test_env();
	test_missing();
	test_env_names();
	TAU_TEST_REPORT("test_auth");
}
