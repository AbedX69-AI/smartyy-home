#pragma once
/* Host-test stub of FreeRTOS core types — single-threaded, locks are no-ops. */
#include <stdint.h>

typedef uint32_t TickType_t;
typedef int      BaseType_t;
typedef unsigned UBaseType_t;

#define pdTRUE   1
#define pdFALSE  0
#define pdPASS   1
#define pdFAIL   0

#define portMAX_DELAY 0xFFFFFFFFu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))

/*
 * Spinlock / critical section. Real FreeRTOS uses these to guard data shared
 * between tasks and ISRs; the host tests are single-threaded, so they reduce
 * to nothing. Declared as a struct rather than a bare typedef so that misuse
 * (passing the lock by value, forgetting the &) still fails to compile here
 * the same way it would on target.
 */
typedef struct { uint32_t owner; uint32_t count; } portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED { 0, 0 }
#define portENTER_CRITICAL(mux)  do { (void)(mux); } while (0)
#define portEXIT_CRITICAL(mux)   do { (void)(mux); } while (0)
#define portENTER_CRITICAL_ISR(mux) do { (void)(mux); } while (0)
#define portEXIT_CRITICAL_ISR(mux)  do { (void)(mux); } while (0)
