#pragma once
/* Host-test stub — timers are registered but never auto-fire; tests call
 * test_timer_fire_all() to trigger callbacks deterministically. */
#include "freertos/FreeRTOS.h"

typedef void* TimerHandle_t;
typedef void (*TimerCallbackFunction_t)(TimerHandle_t);

#ifdef __cplusplus
extern "C" {
#endif
TimerHandle_t xTimerCreate(const char* name, TickType_t period,
                           BaseType_t auto_reload, void* id,
                           TimerCallbackFunction_t cb);
BaseType_t xTimerStart(TimerHandle_t t, TickType_t ticks);
BaseType_t xTimerStop(TimerHandle_t t, TickType_t ticks);
BaseType_t xTimerDelete(TimerHandle_t t, TickType_t ticks);
void* pvTimerGetTimerID(TimerHandle_t t);

/* Test support: fire every registered (started) timer once. */
void test_timer_fire_all(void);
#ifdef __cplusplus
}
#endif
