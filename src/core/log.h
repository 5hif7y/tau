#ifndef TAU_CORE_LOG_H
#define TAU_CORE_LOG_H

#include "core/err.h"

typedef enum {
	TAU_LOG_ERROR = 0,
	TAU_LOG_WARN,
	TAU_LOG_INFO,
	TAU_LOG_DEBUG,
	TAU_LOG_TRACE,
	TAU_LOG_OFF
} tau_log_level;

void tau_log_init_from_env(void);
void tau_log_set_level(tau_log_level level);
tau_log_level tau_log_get_level(void);
int tau_log_level_parse(const char *name, tau_log_level *out);
const char *tau_log_level_name(tau_log_level level);
void tau_log_emit(tau_log_level level, const char *fmt, ...) TAU_PRINTF(2, 3);

#define tau_log_error(...) tau_log_emit(TAU_LOG_ERROR, __VA_ARGS__)
#define tau_log_warn(...) tau_log_emit(TAU_LOG_WARN, __VA_ARGS__)
#define tau_log_info(...) tau_log_emit(TAU_LOG_INFO, __VA_ARGS__)
#define tau_log_debug(...) tau_log_emit(TAU_LOG_DEBUG, __VA_ARGS__)
#define tau_log_trace(...) tau_log_emit(TAU_LOG_TRACE, __VA_ARGS__)

#endif
