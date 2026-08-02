/*
 * =============================================================================
 * FILE:        sleep_manager.h
 * AUTHOR:      AbedX69
 * CREATED:     2026-02-18
 * VERSION:     1.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x)
 * =============================================================================
 * 
 * Sleep Manager — Deep sleep wrapper for battery-powered devices.
 * 
 * Provides:
 *   - Timer-based deep sleep (wake every N seconds)
 *   - GPIO wakeup (button press, sensor interrupt)
 *   - Pre-sleep callback (send last heartbeat, flush data)
 *   - Post-wake detection (why did we wake up?)
 *   - Boot count tracking (persisted in RTC memory)
 * 
 * =============================================================================
 * BEGINNER'S GUIDE: DEEP SLEEP
 * =============================================================================
 * 
 * Deep sleep turns off almost everything — CPU, WiFi, RAM.
 * Only the RTC (Real Time Clock) domain stays alive.
 * Power consumption drops from ~100mA to ~10µA.
 * 
 * On wake-up, the chip REBOOTS from scratch — app_main() runs again.
 * But RTC memory survives, so we can store a boot counter and
 * know that "this is wake #47, we've been running for 23 hours."
 * 
 *     Normal operation              Deep sleep
 *     ┌──────────────┐             ┌──────────────┐
 *     │ CPU: ON       │             │ CPU: OFF      │
 *     │ WiFi: ON      │  sleep()   │ WiFi: OFF     │
 *     │ RAM: ON       │ ─────────→ │ RAM: OFF      │
 *     │ ~100mA        │             │ ~10µA         │
 *     └──────────────┘             └──────────────┘
 *           ↑                            │
 *           └──── wake (timer/GPIO) ─────┘
 *                 (full reboot)
 * 
 * TYPICAL BATTERY SENSOR CYCLE:
 *   1. Wake up (timer, every 30s)
 *   2. Read sensor (50ms)
 *   3. Init ESP-NOW, broadcast reading (200ms)
 *   4. Go back to sleep
 *   Total awake: ~300ms out of 30,000ms = 1% duty cycle
 *   Battery life: months on a coin cell
 * 
 * =============================================================================
 * USAGE
 * =============================================================================
 * 
 *     SleepManager& sleep = SleepManager::instance();
 * 
 *     // Check why we woke up
 *     if (sleep.isFirstBoot()) {
 *         // Full initialization
 *     } else {
 *         // Quick wake: just read sensor and send
 *     }
 * 
 *     // Do work...
 *     readSensor();
 *     broadcastData();
 * 
 *     // Go to sleep for 30 seconds
 *     sleep.sleepFor(30);
 * 
 * =============================================================================
 */

#ifndef SLEEP_MANAGER_H
#define SLEEP_MANAGER_H

#include <cstdint>
#include <functional>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_sleep.h"

/* ─── Wakeup Reason ──────────────────────────────────────────────────────── */

enum class WakeReason : uint8_t {
    FIRST_BOOT,  ///< First power on (not a wake from sleep)
    TIMER,       ///< Timer expired
    GPIO,        ///< External GPIO triggered wake
    TOUCHPAD,    ///< Capacitive touch
    OTHER,       ///< ULP, UART, etc.
};

/* ─── Pre-sleep callback ─────────────────────────────────────────────────── */
using PreSleepCb = std::function<void()>;

/* ─── Main Class ─────────────────────────────────────────────────────────── */

class SleepManager {
public:
    static SleepManager& instance();
    SleepManager(const SleepManager&)            = delete;
    SleepManager& operator=(const SleepManager&) = delete;

    /* ─── Wake Info ────────────────────────────────────────────────── */

    /** @brief Why did we wake up? */
    WakeReason getWakeReason() const;

    /** @brief Is this a fresh power-on (not waking from sleep)? */
    bool isFirstBoot() const;

    /** @brief How many times have we booted (persists across deep sleep) */
    uint32_t getBootCount() const;

    /** @brief Which GPIO triggered the wakeup (if GPIO wake) */
    int getWakeGPIO() const;

    /* ─── Pure helpers ─────────────────────────────────────────────── */
    /*
     * The two pieces of real logic in this class, pulled out so they can be
     * exercised directly.
     *
     * The wake reason is a boot-time fact: the constructor reads the cause
     * once and latches it, which is correct behaviour but means a single
     * process only ever observes one of the five mappings. Keeping the table
     * as a pure function is the difference between testing all five and
     * testing whichever one the test binary happened to boot with.
     */

    /** @brief Map an ESP-IDF wake cause onto a WakeReason. */
    static WakeReason reasonFromCause(esp_sleep_wakeup_cause_t cause);

    /**
     * @brief Index of the lowest set bit in an ext1 wake mask.
     * @return 0-63, or -1 if no bit is set.
     */
    static int lowestSetBit(uint64_t mask);

    /* ─── Sleep Configuration ──────────────────────────────────────── */

    /**
     * @brief Enable timer wakeup.
     * @param seconds  Sleep duration
     */
    void enableTimerWake(uint32_t seconds);

    /**
     * @brief Enable GPIO wakeup (ext0: single pin, level-triggered).
     * @param gpio_num  Pin number
     * @param level     0 = wake on LOW, 1 = wake on HIGH
     */
    void enableGPIOWake(int gpio_num, int level);

    /**
     * @brief Enable GPIO wakeup (ext1: multiple pins, any can wake).
     * @param pin_mask  Bitmask of pins (e.g., (1ULL << 4) | (1ULL << 5))
     * @param mode      ESP_EXT1_WAKEUP_ANY_HIGH or ESP_EXT1_WAKEUP_ALL_LOW
     */
    void enableMultiGPIOWake(uint64_t pin_mask, esp_sleep_ext1_wakeup_mode_t mode);

    /**
     * @brief Set a callback to run just before entering sleep.
     * Use this to send a final heartbeat, flush NVS, etc.
     */
    void setPreSleepCallback(PreSleepCb cb);

    /* ─── Enter Sleep ──────────────────────────────────────────────── */

    /**
     * @brief Enter deep sleep for N seconds.
     * Configures timer wake + calls pre-sleep callback + sleeps.
     * Does NOT return — chip reboots on wake.
     */
    void sleepFor(uint32_t seconds);

    /**
     * @brief Enter deep sleep with previously configured wakeup sources.
     * Call enableTimerWake() and/or enableGPIOWake() first.
     * Does NOT return.
     */
    void sleepNow();

private:
    SleepManager();
    ~SleepManager() = default;

    WakeReason _reason;
    PreSleepCb _pre_sleep_cb;
};

#endif  // SLEEP_MANAGER_H
