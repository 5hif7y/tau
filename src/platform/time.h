#ifndef TAU_PLATFORM_TIME_H
#define TAU_PLATFORM_TIME_H

#include <stdint.h>

uint64_t tau_now_ms(void);
/* Wall-clock milliseconds since the Unix epoch, for message/session timestamps. */
uint64_t tau_wall_ms(void);
uint64_t tau_now_us(void);
void tau_sleep_ms(uint32_t ms);

#endif
