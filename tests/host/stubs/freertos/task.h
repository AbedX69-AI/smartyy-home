#pragma once
/*
 * Host-test stub of freertos/task.h.
 *
 * vTaskDelay() is a no-op rather than a real sleep. The tests that reach it
 * are checking ordering — that a pre-sleep callback runs before the chip goes
 * down — and actually waiting would add real seconds to the suite while
 * proving nothing extra. Anything that cares about elapsed time uses the fake
 * clock in esp_timer.h instead.
 */
#include "FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

static inline void vTaskDelay(TickType_t ticks) {
    (void)ticks;
}

#ifdef __cplusplus
}
#endif
