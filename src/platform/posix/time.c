#include "platform/time.h"

#include <errno.h>
#include <time.h>

uint64_t tau_now_us(void) {
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
		return 0;
	}
	return ((uint64_t)ts.tv_sec * 1000000ULL) + ((uint64_t)ts.tv_nsec / 1000ULL);
}

uint64_t tau_now_ms(void) {
	return tau_now_us() / 1000ULL;
}

uint64_t tau_wall_ms(void) {
	struct timespec ts;

	if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
		return 0;
	}
	return ((uint64_t)ts.tv_sec * 1000ULL) + ((uint64_t)ts.tv_nsec / 1000000ULL);
}

void tau_sleep_ms(uint32_t ms) {
	struct timespec req;
	struct timespec rem;

	req.tv_sec = (time_t)(ms / 1000u);
	req.tv_nsec = (long)(ms % 1000u) * 1000000L;
	while (nanosleep(&req, &rem) != 0 && errno == EINTR) {
		req = rem;
	}
}
