/* Host-test stub of esp_sleep.h — see the header for why. */
#include "esp_sleep.h"

static esp_sleep_wakeup_cause_t s_cause = ESP_SLEEP_WAKEUP_UNDEFINED;
static uint64_t s_ext1_status           = 0;

static int s_entered        = 0;
static uint64_t s_timer_us  = 0;
static int s_ext0_pin       = -1;
static int s_ext0_level     = -1;
static uint64_t s_ext1_mask = 0;
static int s_ext1_mode      = -1;

static int s_seq          = 0;
static int s_seq_of_sleep = 0;

esp_sleep_wakeup_cause_t esp_sleep_get_wakeup_cause(void) {
    return s_cause;
}

uint64_t esp_sleep_get_ext1_wakeup_status(void) {
    return s_ext1_status;
}

esp_err_t esp_sleep_enable_timer_wakeup(uint64_t time_us) {
    s_timer_us = time_us;
    s_seq++;
    return ESP_OK;
}

esp_err_t esp_sleep_enable_ext0_wakeup(gpio_num_t gpio, int level) {
    s_ext0_pin   = (int)gpio;
    s_ext0_level = level;
    s_seq++;
    return ESP_OK;
}

esp_err_t esp_sleep_enable_ext1_wakeup(uint64_t mask, esp_sleep_ext1_wakeup_mode_t mode) {
    s_ext1_mask = mask;
    s_ext1_mode = (int)mode;
    s_seq++;
    return ESP_OK;
}

void esp_deep_sleep_start(void) {
    /*
     * On a device this never returns. Returning here is what makes the
     * ordering testable at all — a pre-sleep callback registered but invoked
     * after this point would simply never run, and nothing on hardware would
     * report that.
     */
    s_entered++;
    s_seq++;
    s_seq_of_sleep = s_seq;
}

void test_sleep_reset(void) {
    s_cause        = ESP_SLEEP_WAKEUP_UNDEFINED;
    s_ext1_status  = 0;
    s_entered      = 0;
    s_timer_us     = 0;
    s_ext0_pin     = -1;
    s_ext0_level   = -1;
    s_ext1_mask    = 0;
    s_ext1_mode    = -1;
    s_seq          = 0;
    s_seq_of_sleep = 0;
}

void test_sleep_set_cause(esp_sleep_wakeup_cause_t cause) {
    s_cause = cause;
}

void test_sleep_set_ext1_status(uint64_t mask) {
    s_ext1_status = mask;
}

int test_sleep_entered_count(void) {
    return s_entered;
}
uint64_t test_sleep_last_timer_us(void) {
    return s_timer_us;
}
int test_sleep_last_ext0_pin(void) {
    return s_ext0_pin;
}
int test_sleep_last_ext0_level(void) {
    return s_ext0_level;
}
uint64_t test_sleep_last_ext1_mask(void) {
    return s_ext1_mask;
}
int test_sleep_last_ext1_mode(void) {
    return s_ext1_mode;
}
int test_sleep_seq_of_deep_sleep(void) {
    return s_seq_of_sleep;
}
