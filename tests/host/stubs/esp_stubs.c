/* Implementations for the host-test stubs. */
#include <string.h>
#include "esp_err.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"

/* ── esp_err ─────────────────────────────────────────────────────────── */
const char* esp_err_to_name(esp_err_t code) {
    switch (code) {
        case ESP_OK:
            return "ESP_OK";
        case ESP_FAIL:
            return "ESP_FAIL";
        case ESP_ERR_NO_MEM:
            return "ESP_ERR_NO_MEM";
        case ESP_ERR_INVALID_ARG:
            return "ESP_ERR_INVALID_ARG";
        case ESP_ERR_INVALID_STATE:
            return "ESP_ERR_INVALID_STATE";
        case ESP_ERR_INVALID_SIZE:
            return "ESP_ERR_INVALID_SIZE";
        case ESP_ERR_NOT_FOUND:
            return "ESP_ERR_NOT_FOUND";
        case ESP_ERR_NOT_SUPPORTED:
            return "ESP_ERR_NOT_SUPPORTED";
        case ESP_ERR_TIMEOUT:
            return "ESP_ERR_TIMEOUT";
        case ESP_ERR_INVALID_CRC:
            return "ESP_ERR_INVALID_CRC";
        case ESP_ERR_INVALID_MAC:
            return "ESP_ERR_INVALID_MAC";
        default:
            return "ESP_ERR_UNKNOWN";
    }
}

/* ── esp_mac ─────────────────────────────────────────────────────────── */
static const uint8_t TEST_SELF_MAC[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0xAA};

esp_err_t esp_read_mac(uint8_t* mac, esp_mac_type_t type) {
    (void)type;
    memcpy(mac, TEST_SELF_MAC, 6);
    return ESP_OK;
}

/* ── esp_timer (fake clock) ──────────────────────────────────────────── */
static int64_t fake_time_us = 1000000; /* start at t=1s, not 0 */

int64_t esp_timer_get_time(void) {
    return fake_time_us;
}
void test_time_set_us(int64_t us) {
    fake_time_us = us;
}
void test_time_advance_us(int64_t us) {
    fake_time_us += us;
}

/*
 * A fresh, always-later starting point for the next test.
 *
 * esp_timer_get_time() is monotonic since boot on a real device, so components
 * are entitled to latch a timestamp and compare against it forever. Several do:
 * PairingAgent's announce limiter and Notify's auto-dismiss both hold one.
 *
 * A setUp() that rewinds the clock to a fixed origin leaves those timestamps
 * in the future, and the comparison silently reads as "not due yet" — the
 * component stops doing its job for the rest of the run, with no error. Both
 * of those suites lost a test to exactly that before this existed.
 *
 * Singletons cannot be torn down between tests, so isolation has to come from
 * the clock moving forward instead. An hour is far more than any interval in
 * this codebase, so every timer is comfortably expired when a test begins.
 */
int64_t test_time_next_epoch(void) {
    static int64_t epoch = 1000000;
    epoch += 3600LL * 1000000;
    fake_time_us = epoch;
    return epoch;
}

/* ── freertos semaphores ─────────────────────────────────────────────── */
/*
 * Mutexes are no-ops (single-threaded tests can never contend). Binary
 * semaphores carry a real 0/1 token so Protocol's ACK wait — and therefore
 * the transport fallback chain — is actually exercised. See semphr.h.
 */
#define MAX_TEST_SEMS 16
typedef struct {
    int used;
    int is_mutex;
    int token;
} test_sem_t;
static test_sem_t sems[MAX_TEST_SEMS];

static SemaphoreHandle_t sem_alloc(int is_mutex) {
    for (int i = 0; i < MAX_TEST_SEMS; i++) {
        if (!sems[i].used) {
            sems[i].used     = 1;
            sems[i].is_mutex = is_mutex;
            sems[i].token    = 0;
            return (SemaphoreHandle_t)&sems[i];
        }
    }
    return 0;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void) {
    return sem_alloc(1);
}
SemaphoreHandle_t xSemaphoreCreateBinary(void) {
    return sem_alloc(0);
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t t) {
    (void)t;
    if (!s)
        return pdFALSE;
    test_sem_t* sem = (test_sem_t*)s;
    if (sem->is_mutex)
        return pdTRUE;
    if (sem->token > 0) {
        sem->token = 0;
        return pdTRUE;
    }
    return pdFALSE; /* models an expired timeout */
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t s) {
    if (!s)
        return pdFALSE;
    test_sem_t* sem = (test_sem_t*)s;
    if (!sem->is_mutex)
        sem->token = 1;
    return pdTRUE;
}

void vSemaphoreDelete(SemaphoreHandle_t s) {
    if (s)
        ((test_sem_t*)s)->used = 0;
}

/* ── freertos timers (manual fire) ───────────────────────────────────── */
#define MAX_TEST_TIMERS 8
typedef struct {
    TimerCallbackFunction_t cb;
    void* id;
    int started;
    int used;
} test_timer_t;

static test_timer_t timers[MAX_TEST_TIMERS];

TimerHandle_t xTimerCreate(const char* name, TickType_t period, BaseType_t auto_reload, void* id,
                           TimerCallbackFunction_t cb) {
    (void)name;
    (void)period;
    (void)auto_reload;
    for (int i = 0; i < MAX_TEST_TIMERS; i++) {
        if (!timers[i].used) {
            timers[i] = (test_timer_t){.cb = cb, .id = id, .started = 0, .used = 1};
            return (TimerHandle_t)&timers[i];
        }
    }
    return 0;
}

BaseType_t xTimerStart(TimerHandle_t t, TickType_t ticks) {
    (void)ticks;
    if (t)
        ((test_timer_t*)t)->started = 1;
    return pdPASS;
}

BaseType_t xTimerStop(TimerHandle_t t, TickType_t ticks) {
    (void)ticks;
    if (t)
        ((test_timer_t*)t)->started = 0;
    return pdPASS;
}

BaseType_t xTimerDelete(TimerHandle_t t, TickType_t ticks) {
    (void)ticks;
    if (t)
        ((test_timer_t*)t)->used = 0;
    return pdPASS;
}

void* pvTimerGetTimerID(TimerHandle_t t) {
    return t ? ((test_timer_t*)t)->id : 0;
}

void test_timer_fire_all(void) {
    for (int i = 0; i < MAX_TEST_TIMERS; i++) {
        if (timers[i].used && timers[i].started && timers[i].cb) {
            timers[i].cb((TimerHandle_t)&timers[i]);
        }
    }
}

/* ── esp_random (deterministic PRNG for repeatable tests) ────────────── */
/* xorshift32: the tests only need distinct, non-zero values, not entropy. */
static uint32_t rng_state = 0x12345678u;

uint32_t esp_random(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

void test_random_seed(uint32_t seed) {
    rng_state = seed ? seed : 1u;
}
