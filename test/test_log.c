#include "core/log.h"
#include "test.h"

#include <stdlib.h>

static void test_parse(void) {
	tau_log_level level = TAU_LOG_OFF;

	TAU_CHECK_INT_EQ(tau_log_level_parse("error", &level), 0);
	TAU_CHECK_INT_EQ(level, TAU_LOG_ERROR);
	TAU_CHECK_INT_EQ(tau_log_level_parse("warn", &level), 0);
	TAU_CHECK_INT_EQ(level, TAU_LOG_WARN);
	TAU_CHECK_INT_EQ(tau_log_level_parse("info", &level), 0);
	TAU_CHECK_INT_EQ(level, TAU_LOG_INFO);
	TAU_CHECK_INT_EQ(tau_log_level_parse("debug", &level), 0);
	TAU_CHECK_INT_EQ(level, TAU_LOG_DEBUG);
	TAU_CHECK_INT_EQ(tau_log_level_parse("trace", &level), 0);
	TAU_CHECK_INT_EQ(level, TAU_LOG_TRACE);
	TAU_CHECK_INT_EQ(tau_log_level_parse("off", &level), 0);
	TAU_CHECK_INT_EQ(level, TAU_LOG_OFF);
	TAU_CHECK(tau_log_level_parse("nope", &level) != 0);
	TAU_CHECK(tau_log_level_parse(NULL, &level) != 0);
}

static void test_names(void) {
	TAU_CHECK_STR_EQ(tau_log_level_name(TAU_LOG_ERROR), "error");
	TAU_CHECK_STR_EQ(tau_log_level_name(TAU_LOG_WARN), "warn");
	TAU_CHECK_STR_EQ(tau_log_level_name(TAU_LOG_OFF), "off");
}

static void test_env(void) {
	TAU_CHECK_INT_EQ(setenv("TAU_LOG", "debug", 1), 0);
	tau_log_init_from_env();
	TAU_CHECK_INT_EQ(tau_log_get_level(), TAU_LOG_DEBUG);
	tau_log_set_level(TAU_LOG_WARN);
	TAU_CHECK_INT_EQ(tau_log_get_level(), TAU_LOG_WARN);
	TAU_CHECK_INT_EQ(setenv("TAU_LOG", "invalid", 1), 0);
	tau_log_init_from_env();
	TAU_CHECK_INT_EQ(tau_log_get_level(), TAU_LOG_WARN);
}

int main(void) {
	test_parse();
	test_names();
	test_env();
	TAU_TEST_REPORT("test_log");
}
