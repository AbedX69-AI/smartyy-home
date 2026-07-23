/*
 * =============================================================================
 * FILE:        sleep_manager.cpp
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * =============================================================================
 */

#include "sleep_manager.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"  /* vTaskDelay / pdMS_TO_TICKS */
#include "freertos/task.h"

static const char* TAG = "SleepMgr";

/* RTC memory survives deep sleep (but NOT power cycle) */
RTC_DATA_ATTR static uint32_t rtc_boot_count = 0;

/* =============================================================================
 * SINGLETON
 * ========================================================================== */

SleepManager& SleepManager::instance() {
    static SleepManager inst;
    return inst;
}

SleepManager::SleepManager()
    : _pre_sleep_cb(nullptr)
{
    /* Increment boot counter (persists across deep sleep) */
    rtc_boot_count++;

    /* Determine wake reason */
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    switch (cause) {
        case ESP_SLEEP_WAKEUP_UNDEFINED:
            _reason = WakeReason::FIRST_BOOT;
            break;
        case ESP_SLEEP_WAKEUP_TIMER:
            _reason = WakeReason::TIMER;
            break;
        case ESP_SLEEP_WAKEUP_EXT0:
        case ESP_SLEEP_WAKEUP_EXT1:
            _reason = WakeReason::GPIO;
            break;
        case ESP_SLEEP_WAKEUP_TOUCHPAD:
            _reason = WakeReason::TOUCHPAD;
            break;
        default:
            _reason = WakeReason::OTHER;
            break;
    }

    const char* reason_str = isFirstBoot() ? "FIRST BOOT" :
                             (_reason == WakeReason::TIMER) ? "TIMER" :
                             (_reason == WakeReason::GPIO) ? "GPIO" :
                             (_reason == WakeReason::TOUCHPAD) ? "TOUCH" : "OTHER";

    ESP_LOGI(TAG, "Boot #%lu — wake reason: %s",
             (unsigned long)rtc_boot_count, reason_str);
}

/* =============================================================================
 * WAKE INFO
 * ========================================================================== */

WakeReason SleepManager::getWakeReason() const { return _reason; }

bool SleepManager::isFirstBoot() const {
    return _reason == WakeReason::FIRST_BOOT;
}

uint32_t SleepManager::getBootCount() const { return rtc_boot_count; }

int SleepManager::getWakeGPIO() const {
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();

    if (cause == ESP_SLEEP_WAKEUP_EXT0) {
        /* ext0 doesn't tell which pin — the caller already knows
         * since they configured it */
        return -1;
    }

    if (cause == ESP_SLEEP_WAKEUP_EXT1) {
        uint64_t status = esp_sleep_get_ext1_wakeup_status();
        /* Find first set bit */
        for (int i = 0; i < 40; i++) {
            if (status & (1ULL << i)) return i;
        }
    }

    return -1;
}

/* =============================================================================
 * CONFIGURATION
 * ========================================================================== */

void SleepManager::enableTimerWake(uint32_t seconds) {
    esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
    ESP_LOGI(TAG, "Timer wake enabled: %lu s", (unsigned long)seconds);
}

void SleepManager::enableGPIOWake(int gpio_num, int level) {
    esp_sleep_enable_ext0_wakeup((gpio_num_t)gpio_num, level);
    ESP_LOGI(TAG, "GPIO wake enabled: pin %d level %d", gpio_num, level);
}

void SleepManager::enableMultiGPIOWake(uint64_t pin_mask,
                                         esp_sleep_ext1_wakeup_mode_t mode) {
    esp_sleep_enable_ext1_wakeup(pin_mask, mode);
    ESP_LOGI(TAG, "Multi-GPIO wake enabled: mask 0x%llX", pin_mask);
}

void SleepManager::setPreSleepCallback(PreSleepCb cb) {
    _pre_sleep_cb = cb;
}

/* =============================================================================
 * ENTER SLEEP
 * ========================================================================== */

void SleepManager::sleepFor(uint32_t seconds) {
    enableTimerWake(seconds);
    sleepNow();
}

void SleepManager::sleepNow() {
    ESP_LOGI(TAG, "Entering deep sleep (boot #%lu)...",
             (unsigned long)rtc_boot_count);

    /* Run pre-sleep callback */
    if (_pre_sleep_cb) {
        _pre_sleep_cb();
    }

    /* Small delay to let UART flush */
    vTaskDelay(pdMS_TO_TICKS(50));

    /* Goodbye. See you on the other side (app_main). */
    esp_deep_sleep_start();

    /* Never reached */
}
