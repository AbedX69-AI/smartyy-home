#pragma once
/*
 * Host-test stub of esp_sleep.h.
 *
 * Deep sleep is the one thing a host cannot do: esp_deep_sleep_start() never
 * returns on a device, the chip reboots, and everything after it is dead code
 * by definition. That makes the ordering *around* it the part worth testing —
 * a pre-sleep callback placed after the sleep call is a callback that never
 * runs, and on hardware the symptom is a device that simply stops reporting
 * with nothing in any log to say why.
 *
 * So here esp_deep_sleep_start() returns, and records that it was reached.
 */
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* RTC memory is ordinary static memory on the host. Nothing survives a
 * "reboot" here because there is no reboot. */
#define RTC_DATA_ATTR

typedef int gpio_num_t;

typedef enum {
    ESP_SLEEP_WAKEUP_UNDEFINED = 0,
    ESP_SLEEP_WAKEUP_ALL       = 1,
    ESP_SLEEP_WAKEUP_EXT0      = 2,
    ESP_SLEEP_WAKEUP_EXT1      = 3,
    ESP_SLEEP_WAKEUP_TIMER     = 4,
    ESP_SLEEP_WAKEUP_TOUCHPAD  = 5,
    ESP_SLEEP_WAKEUP_ULP       = 6,
    ESP_SLEEP_WAKEUP_GPIO      = 7,
    ESP_SLEEP_WAKEUP_UART      = 8,
} esp_sleep_wakeup_cause_t;

typedef enum {
    ESP_EXT1_WAKEUP_ALL_LOW  = 0,
    ESP_EXT1_WAKEUP_ANY_HIGH = 1,
} esp_sleep_ext1_wakeup_mode_t;

/* ─── The stubbed API ────────────────────────────────────────────────────── */

esp_sleep_wakeup_cause_t esp_sleep_get_wakeup_cause(void);
uint64_t esp_sleep_get_ext1_wakeup_status(void);
esp_err_t esp_sleep_enable_timer_wakeup(uint64_t time_us);
esp_err_t esp_sleep_enable_ext0_wakeup(gpio_num_t gpio, int level);
esp_err_t esp_sleep_enable_ext1_wakeup(uint64_t mask, esp_sleep_ext1_wakeup_mode_t mode);
void esp_deep_sleep_start(void);

/* ─── Test-side control and observation ──────────────────────────────────── */

void test_sleep_reset(void);
void test_sleep_set_cause(esp_sleep_wakeup_cause_t cause);
void test_sleep_set_ext1_status(uint64_t mask);

/** How many times esp_deep_sleep_start() was reached. */
int test_sleep_entered_count(void);
/** Microseconds passed to the last esp_sleep_enable_timer_wakeup(). */
uint64_t test_sleep_last_timer_us(void);
/** Pin and level from the last esp_sleep_enable_ext0_wakeup(). */
int test_sleep_last_ext0_pin(void);
int test_sleep_last_ext0_level(void);
/** Mask and mode from the last esp_sleep_enable_ext1_wakeup(). */
uint64_t test_sleep_last_ext1_mask(void);
int test_sleep_last_ext1_mode(void);

/**
 * Order marker: incremented by every recorded call, so a test can assert that
 * one thing happened before another rather than merely that both happened.
 */
int test_sleep_seq_of_deep_sleep(void);

#ifdef __cplusplus
}
#endif
