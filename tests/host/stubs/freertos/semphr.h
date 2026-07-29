#pragma once
/*
 * Host-test stub of freertos/semphr.h.
 *
 * Mutexes are no-ops: the tests are single-threaded, so a mutex take can
 * never actually contend and must always succeed.
 *
 * Binary semaphores are NOT no-ops. Protocol::send() waits on one for an
 * ACK, and a stub that always returned pdTRUE would make every send look
 * successful — leaving the transport fallback chain completely untested.
 * Instead the stub models a real 0/1 token:
 *
 *     take -> token present ? consume it and pass : fail immediately
 *     give -> set the token
 *
 * Tests drive this by having a fake transport's send function synchronously
 * call Protocol::ingest() with an ACK frame, which sets the token before
 * send() reaches its take. A transport that stays silent leaves the token
 * clear, the take fails, and the fallback chain advances — exactly what a
 * real timeout produces on hardware.
 */
#include "freertos/FreeRTOS.h"

typedef void* SemaphoreHandle_t;

#ifdef __cplusplus
extern "C" {
#endif
SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
void vSemaphoreDelete(SemaphoreHandle_t s);
#ifdef __cplusplus
}
#endif
