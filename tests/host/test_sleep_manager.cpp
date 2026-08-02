/**
 * Host-side Unity tests for the deep-sleep manager.
 *
 * This is the component a battery sensor's life expectancy rests on, and it
 * had no tests. Most of it is a thin wrapper over ESP-IDF calls that a host
 * cannot meaningfully exercise, but three things in it are real logic and all
 * three fail silently on hardware when they are wrong:
 *
 *   - the wake-cause mapping, which decides whether a device does a full boot
 *     or a quick read-and-send;
 *   - the ext1 pin scan, which tells the caller *which* pin woke it;
 *   - the ordering inside sleepNow(), where a pre-sleep callback invoked after
 *     esp_deep_sleep_start() would simply never run — the chip is already
 *     gone, and no log would ever say so.
 *
 * esp_sleep is stubbed (stubs/esp_sleep.h) so deep sleep returns instead of
 * ending the process, which is what makes that ordering observable.
 */
#include <cstdint>

#include "unity.h"

#include "esp_sleep.h"
#include "sleep_manager.h"

static SleepManager& sm() {
    return SleepManager::instance();
}

void setUp(void) {
    test_sleep_reset();
    sm().setPreSleepCallback(nullptr);
}

void tearDown(void) {}

/* ─── The wake-cause table ───────────────────────────────────────────────── */

static void test_an_undefined_cause_means_a_cold_boot(void) {
    /* This is the one that decides between full initialisation and a quick
     * wake, so getting it wrong either wastes the battery it exists to save
     * or skips setup the device needs. */
    TEST_ASSERT_EQUAL_INT((int)WakeReason::FIRST_BOOT,
                          (int)SleepManager::reasonFromCause(ESP_SLEEP_WAKEUP_UNDEFINED));
}

static void test_a_timer_cause_means_a_timer_wake(void) {
    TEST_ASSERT_EQUAL_INT((int)WakeReason::TIMER,
                          (int)SleepManager::reasonFromCause(ESP_SLEEP_WAKEUP_TIMER));
}

static void test_both_external_pin_causes_mean_gpio(void) {
    /* ext0 and ext1 are two hardware paths to the same idea: a pin changed.
     * Callers should not have to know which one was configured. */
    TEST_ASSERT_EQUAL_INT((int)WakeReason::GPIO,
                          (int)SleepManager::reasonFromCause(ESP_SLEEP_WAKEUP_EXT0));
    TEST_ASSERT_EQUAL_INT((int)WakeReason::GPIO,
                          (int)SleepManager::reasonFromCause(ESP_SLEEP_WAKEUP_EXT1));
}

static void test_a_touchpad_cause_means_touchpad(void) {
    TEST_ASSERT_EQUAL_INT((int)WakeReason::TOUCHPAD,
                          (int)SleepManager::reasonFromCause(ESP_SLEEP_WAKEUP_TOUCHPAD));
}

static void test_anything_else_means_other(void) {
    /* The enum is ESP-IDF's and grows with each chip. Unrecognised must land
     * on OTHER rather than falling through to FIRST_BOOT, which would send a
     * device through full initialisation every time it woke. */
    TEST_ASSERT_EQUAL_INT((int)WakeReason::OTHER,
                          (int)SleepManager::reasonFromCause(ESP_SLEEP_WAKEUP_ULP));
    TEST_ASSERT_EQUAL_INT((int)WakeReason::OTHER,
                          (int)SleepManager::reasonFromCause(ESP_SLEEP_WAKEUP_UART));
    TEST_ASSERT_EQUAL_INT((int)WakeReason::OTHER,
                          (int)SleepManager::reasonFromCause((esp_sleep_wakeup_cause_t)99));
}

static void test_only_a_cold_boot_counts_as_a_first_boot(void) {
    /* Every non-UNDEFINED cause must map to something that is not FIRST_BOOT,
     * or isFirstBoot() stops meaning anything. */
    const esp_sleep_wakeup_cause_t woken[] = {
            ESP_SLEEP_WAKEUP_TIMER,    ESP_SLEEP_WAKEUP_EXT0, ESP_SLEEP_WAKEUP_EXT1,
            ESP_SLEEP_WAKEUP_TOUCHPAD, ESP_SLEEP_WAKEUP_ULP,  ESP_SLEEP_WAKEUP_UART,
            ESP_SLEEP_WAKEUP_GPIO,     ESP_SLEEP_WAKEUP_ALL,
    };
    for (esp_sleep_wakeup_cause_t c : woken) {
        TEST_ASSERT_NOT_EQUAL_INT((int)WakeReason::FIRST_BOOT,
                                  (int)SleepManager::reasonFromCause(c));
    }
}

/* ─── The ext1 pin scan ──────────────────────────────────────────────────── */

static void test_the_lowest_set_bit_is_found(void) {
    TEST_ASSERT_EQUAL_INT(0, SleepManager::lowestSetBit(1ULL));
    TEST_ASSERT_EQUAL_INT(4, SleepManager::lowestSetBit(1ULL << 4));
    TEST_ASSERT_EQUAL_INT(39, SleepManager::lowestSetBit(1ULL << 39));
}

static void test_an_empty_mask_reports_no_pin(void) {
    TEST_ASSERT_EQUAL_INT(-1, SleepManager::lowestSetBit(0));
}

static void test_several_pins_at_once_report_the_lowest(void) {
    /* The hardware latches a mask, not an order, so there is no "first" to
     * recover. Reporting the lowest is at least deterministic — a caller that
     * needs to know about all of them should read the mask itself. */
    const uint64_t mask = (1ULL << 5) | (1ULL << 12) | (1ULL << 33);
    TEST_ASSERT_EQUAL_INT(5, SleepManager::lowestSetBit(mask));
}

static void test_the_top_bit_is_reachable(void) {
    /* The mask is a uint64_t, so the scan covers its whole width rather than
     * stopping at one chip's GPIO count. */
    TEST_ASSERT_EQUAL_INT(63, SleepManager::lowestSetBit(1ULL << 63));
}

/* ─── Which pin woke us ──────────────────────────────────────────────────── */

static void test_an_ext1_wake_reports_the_pin(void) {
    test_sleep_set_cause(ESP_SLEEP_WAKEUP_EXT1);
    test_sleep_set_ext1_status(1ULL << 17);
    TEST_ASSERT_EQUAL_INT(17, sm().getWakeGPIO());
}

static void test_an_ext0_wake_reports_no_pin(void) {
    /* ext0 hardware does not record which pin; the caller configured exactly
     * one, so it already knows. Returning a plausible-looking pin number
     * would be worse than admitting it is unknown. */
    test_sleep_set_cause(ESP_SLEEP_WAKEUP_EXT0);
    test_sleep_set_ext1_status(1ULL << 17); /* stale, must be ignored */
    TEST_ASSERT_EQUAL_INT(-1, sm().getWakeGPIO());
}

static void test_a_non_gpio_wake_reports_no_pin(void) {
    test_sleep_set_cause(ESP_SLEEP_WAKEUP_TIMER);
    test_sleep_set_ext1_status(1ULL << 3);
    TEST_ASSERT_EQUAL_INT(-1, sm().getWakeGPIO());
}

static void test_an_ext1_wake_with_an_empty_mask_reports_no_pin(void) {
    test_sleep_set_cause(ESP_SLEEP_WAKEUP_EXT1);
    test_sleep_set_ext1_status(0);
    TEST_ASSERT_EQUAL_INT(-1, sm().getWakeGPIO());
}

/* ─── Configuring wake sources ───────────────────────────────────────────── */

static void test_a_timer_wake_is_configured_in_microseconds(void) {
    /* The API takes seconds and ESP-IDF takes microseconds. A missing factor
     * of a million is a sensor that wakes every 30 microseconds and flattens
     * its battery in an afternoon. */
    sm().enableTimerWake(30);
    TEST_ASSERT_EQUAL_UINT64(30ULL * 1000000ULL, test_sleep_last_timer_us());
}

static void test_a_long_timer_wake_does_not_overflow(void) {
    /* A day in microseconds is 8.64e10 — well past 32 bits. */
    sm().enableTimerWake(86400);
    TEST_ASSERT_EQUAL_UINT64(86400ULL * 1000000ULL, test_sleep_last_timer_us());
}

static void test_a_gpio_wake_passes_pin_and_level_through(void) {
    sm().enableGPIOWake(33, 0);
    TEST_ASSERT_EQUAL_INT(33, test_sleep_last_ext0_pin());
    TEST_ASSERT_EQUAL_INT(0, test_sleep_last_ext0_level());
}

static void test_a_multi_gpio_wake_passes_mask_and_mode_through(void) {
    const uint64_t mask = (1ULL << 4) | (1ULL << 5);
    sm().enableMultiGPIOWake(mask, ESP_EXT1_WAKEUP_ANY_HIGH);
    TEST_ASSERT_EQUAL_UINT64(mask, test_sleep_last_ext1_mask());
    TEST_ASSERT_EQUAL_INT((int)ESP_EXT1_WAKEUP_ANY_HIGH, test_sleep_last_ext1_mode());
}

/* ─── Entering sleep ─────────────────────────────────────────────────────── */

static int g_pre_sleep_calls;
static bool g_slept_when_callback_ran;

static void resetSleepProbe() {
    g_pre_sleep_calls         = 0;
    g_slept_when_callback_ran = false;
}

static void test_sleeping_actually_sleeps(void) {
    sm().sleepNow();
    TEST_ASSERT_EQUAL_INT(1, test_sleep_entered_count());
}

static void test_the_pre_sleep_callback_runs_before_the_chip_goes_down(void) {
    /*
     * The whole point of the hook: flush NVS, send a last heartbeat. Run it
     * one line later and it never executes, the device just vanishes, and
     * there is nothing anywhere to explain the missing data.
     */
    resetSleepProbe();
    sm().setPreSleepCallback([]() {
        g_pre_sleep_calls++;
        g_slept_when_callback_ran = (test_sleep_entered_count() > 0);
    });

    sm().sleepNow();

    TEST_ASSERT_EQUAL_INT(1, g_pre_sleep_calls);
    TEST_ASSERT_FALSE(g_slept_when_callback_ran);
    TEST_ASSERT_EQUAL_INT(1, test_sleep_entered_count());
    sm().setPreSleepCallback(nullptr);
}

static void test_sleeping_without_a_callback_is_fine(void) {
    sm().setPreSleepCallback(nullptr);
    sm().sleepNow();
    TEST_ASSERT_EQUAL_INT(1, test_sleep_entered_count());
}

static void test_sleep_for_configures_the_timer_before_sleeping(void) {
    /* Configuring a wake source after the sleep call would leave a device with
     * no way back — it would need a physical power cycle. */
    sm().sleepFor(60);
    TEST_ASSERT_EQUAL_UINT64(60ULL * 1000000ULL, test_sleep_last_timer_us());
    TEST_ASSERT_EQUAL_INT(1, test_sleep_entered_count());
    /* The timer call was recorded first, so deep sleep is not sequence 1. */
    TEST_ASSERT_EQUAL_INT(2, test_sleep_seq_of_deep_sleep());
}

static void test_sleep_for_zero_still_configures_a_wake_source(void) {
    sm().sleepFor(0);
    TEST_ASSERT_EQUAL_UINT64(0, test_sleep_last_timer_us());
    TEST_ASSERT_EQUAL_INT(1, test_sleep_entered_count());
}

/* ─── Boot counting ──────────────────────────────────────────────────────── */

static void test_the_boot_count_is_set_once_and_stays_put(void) {
    /* It lives in RTC memory and is incremented in the constructor, so it
     * counts wakes, not calls to instance(). A count that climbed on every
     * access would make it useless for the thing it is for. */
    const uint32_t first  = sm().getBootCount();
    const uint32_t second = SleepManager::instance().getBootCount();
    TEST_ASSERT_EQUAL_UINT32(first, second);
    TEST_ASSERT_TRUE(first >= 1);
}

/* ─── The latched reason ─────────────────────────────────────────────────── */

static void test_the_instance_latches_a_reason_at_construction(void) {
    /*
     * The reason is read once, at first instance(), and never re-read — it is
     * a fact about this boot. That is why the table above is tested through
     * the pure function: this process only ever gets one of the five.
     *
     * What can be checked here is that the latch is wired to the table at all,
     * and that it does not drift when the cause underneath it changes.
     */
    const WakeReason latched = sm().getWakeReason();

    test_sleep_set_cause(ESP_SLEEP_WAKEUP_TOUCHPAD);
    TEST_ASSERT_EQUAL_INT((int)latched, (int)sm().getWakeReason());

    test_sleep_set_cause(ESP_SLEEP_WAKEUP_TIMER);
    TEST_ASSERT_EQUAL_INT((int)latched, (int)sm().getWakeReason());

    TEST_ASSERT_EQUAL_INT((int)(latched == WakeReason::FIRST_BOOT), (int)sm().isFirstBoot());
}

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_an_undefined_cause_means_a_cold_boot);
    RUN_TEST(test_a_timer_cause_means_a_timer_wake);
    RUN_TEST(test_both_external_pin_causes_mean_gpio);
    RUN_TEST(test_a_touchpad_cause_means_touchpad);
    RUN_TEST(test_anything_else_means_other);
    RUN_TEST(test_only_a_cold_boot_counts_as_a_first_boot);

    RUN_TEST(test_the_lowest_set_bit_is_found);
    RUN_TEST(test_an_empty_mask_reports_no_pin);
    RUN_TEST(test_several_pins_at_once_report_the_lowest);
    RUN_TEST(test_the_top_bit_is_reachable);

    RUN_TEST(test_an_ext1_wake_reports_the_pin);
    RUN_TEST(test_an_ext0_wake_reports_no_pin);
    RUN_TEST(test_a_non_gpio_wake_reports_no_pin);
    RUN_TEST(test_an_ext1_wake_with_an_empty_mask_reports_no_pin);

    RUN_TEST(test_a_timer_wake_is_configured_in_microseconds);
    RUN_TEST(test_a_long_timer_wake_does_not_overflow);
    RUN_TEST(test_a_gpio_wake_passes_pin_and_level_through);
    RUN_TEST(test_a_multi_gpio_wake_passes_mask_and_mode_through);

    RUN_TEST(test_sleeping_actually_sleeps);
    RUN_TEST(test_the_pre_sleep_callback_runs_before_the_chip_goes_down);
    RUN_TEST(test_sleeping_without_a_callback_is_fine);
    RUN_TEST(test_sleep_for_configures_the_timer_before_sleeping);
    RUN_TEST(test_sleep_for_zero_still_configures_a_wake_source);

    RUN_TEST(test_the_boot_count_is_set_once_and_stays_put);
    RUN_TEST(test_the_instance_latches_a_reason_at_construction);

    return UNITY_END();
}
