#pragma once
/* Host-test stub of esp_timer.h — fake, test-controllable clock. */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int64_t esp_timer_get_time(void);

/* Test support: advance / set the fake clock (µs). */
void test_time_set_us(int64_t us);
void test_time_advance_us(int64_t us);

#ifdef __cplusplus
}
#endif
