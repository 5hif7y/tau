#include "core/log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static tau_log_level g_level = TAU_LOG_INFO;

const char *tau_log_level_name(tau_log_level level) {
	switch (level) {
	case TAU_LOG_ERROR:
		return "error";
	case TAU_LOG_WARN:
		return "warn";
	case TAU_LOG_INFO:
		return "info";
	case TAU_LOG_DEBUG:
		return "debug";
	case TAU_LOG_TRACE:
		return "trace";
	case TAU_LOG_OFF:
		return "off";
	}
	return "unknown";
}

int tau_log_level_parse(const char *name, tau_log_level *out) {
	static const struct {
		const char *name;
		tau_log_level level;
	} table[] = {
		{"error", TAU_LOG_ERROR},
		{"warn", TAU_LOG_WARN},
		{"warning", TAU_LOG_WARN},
		{"info", TAU_LOG_INFO},
		{"debug", TAU_LOG_DEBUG},
		{"trace", TAU_LOG_TRACE},
		{"off", TAU_LOG_OFF},
	};
	size_t i;

	if (name == NULL || out == NULL) {
		return -1;
	}
	for (i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
		if (strcmp(name, table[i].name) == 0) {
			*out = table[i].level;
			return 0;
		}
	}
	return -1;
}

void tau_log_set_level(tau_log_level level) {
	g_level = level;
}

tau_log_level tau_log_get_level(void) {
	return g_level;
}

void tau_log_init_from_env(void) {
	const char *value = getenv("TAU_LOG");
	tau_log_level level;

	if (value == NULL || value[0] == '\0') {
		return;
	}
	if (tau_log_level_parse(value, &level) == 0) {
		g_level = level;
	}
}

void tau_log_emit(tau_log_level level, const char *fmt, ...) {
	va_list args;

	if (level > g_level || g_level == TAU_LOG_OFF) {
		return;
	}
	fprintf(stderr, "tau: %s: ", tau_log_level_name(level));
	va_start(args, fmt);
	(void)vfprintf(stderr, fmt, args);
	va_end(args);
	fputc('\n', stderr);
}
