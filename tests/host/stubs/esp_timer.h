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

/**
 * @brief Jump the fake clock forward to a fresh epoch, and return it.
 *
 * Call this from setUp() instead of test_time_set_us(). See esp_stubs.c for
 * why going backwards between tests corrupts any component that latches a
 * timestamp.
 */
int64_t test_time_next_epoch(void);

#ifdef __cplusplus
}
#endif
