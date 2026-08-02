/**
 * @file pwm_dimmer.cpp
 * @brief MOSFET PWM dimmer implementation (ESP-IDF).
 *
 * @details
 * Implements hardware PWM using ESP32 LEDC peripheral for LED dimming.
 */

#include "pwm_dimmer.h"
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <math.h>

static const char* TAG = "PWM_DIMMER";

/*
 * =============================================================================
 * GAMMA CORRECTION TABLE
 * =============================================================================
 *
 * Pre-calculated gamma correction (gamma = 2.2) for 0-100% input.
 * Output is 0-1000 (scaled for easy math with 10-bit resolution).
 *
 * Formula: output = (input/100)^2.2 * 1000
 * 
 * NOTE: Now uses shared gamma_correction.h instead of local table
 */
#include "gamma_correction.h"

/*
 * =============================================================================
 * CONSTRUCTOR
 * =============================================================================
 */
PWMDimmer::PWMDimmer(gpio_num_t pin, ledc_channel_t channel, ledc_timer_t timer)
    : _pin(pin),
      _channel(channel),
      _timer(timer),
      _resolution(PWM_DIMMER_DEFAULT_RES),
      _max_duty(0),
      _current_brightness(0),
      _initialized(false) {}

/*
 * =============================================================================
 * DESTRUCTOR
 * =============================================================================
 */
PWMDimmer::~PWMDimmer() {
    if (_initialized) {
        off();
        ledc_stop(LEDC_LOW_SPEED_MODE, channel, 0);
    }
}

/*
 * =============================================================================
 * INITIALIZATION
 * =============================================================================
 */
bool PWMDimmer::init(uint32_t frequency, ledc_timer_bit_t res) {
    ESP_LOGI(TAG, "Initializing PWM dimmer (GPIO=%d, Freq=%luHz, Res=%d-bit)", pin, frequency, res);

    _resolution = res;
    _max_duty   = (1 << res) - 1;  // e.g., 10-bit = 1023

    /*
     * -------------------------------------------------------------------------
     * STEP 1: Configure LEDC timer
     * -------------------------------------------------------------------------
     * The timer generates the PWM base frequency. Multiple channels can
     * share the same timer.
     */
    ledc_timer_config_t timerConfig = {};
    timerConfig.speed_mode          = LEDC_LOW_SPEED_MODE;
    timerConfig.duty_resolution     = _resolution;
    timerConfig.timer_num           = _timer;
    timerConfig.freq_hz             = frequency;
    timerConfig.clk_cfg             = LEDC_AUTO_CLK;

    esp_err_t err = ledc_timer_config(&timerConfig);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Timer config failed: %s", esp_err_to_name(err));
        return false;
    }

    /*
     * -------------------------------------------------------------------------
     * STEP 2: Configure LEDC channel
     * -------------------------------------------------------------------------
     * The channel connects a GPIO pin to a timer and controls the duty cycle.
     */
    ledc_channel_config_t channelConfig = {};
    channelConfig.speed_mode            = LEDC_LOW_SPEED_MODE;
    channelConfig._channel              = _channel;
    channelConfig.timer_sel             = _timer;
    channelConfig.gpio_num              = _pin;
    channelConfig.duty                  = 0;  // Start off
    channelConfig.hpoint                = 0;

    err = ledc_channel_config(&channelConfig);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Channel config failed: %s", esp_err_to_name(err));
        return false;
    }

    /*
     * -------------------------------------------------------------------------
     * STEP 3: Enable fade function (for smooth transitions)
     * -------------------------------------------------------------------------
     */
    ledc_fade_func_install(0);

    _initialized = true;
    ESP_LOGI(TAG, "PWM dimmer initialized (maxDuty=%lu)", _max_duty);
    return true;
}

/*
 * =============================================================================
 * SET BRIGHTNESS
 * =============================================================================
 */
void PWMDimmer::setBrightness(uint8_t percent, bool useGamma) {
    if (!_initialized)
        return;

    // Clamp to 0-100
    if (percent > 100)
        percent = 100;

    uint32_t duty;
    if (useGamma) {
        duty = applyGamma(percent);
    } else {
        // Linear mapping
        duty = (uint32_t)percent * _max_duty / 100;
    }

    setDuty(duty);
    _current_brightness = percent;

    ESP_LOGD(TAG, "Brightness set to %d%% (duty=%lu)", percent, duty);
}

/*
 * =============================================================================
 * SET RAW DUTY
 * =============================================================================
 */
void PWMDimmer::setDuty(uint32_t duty) {
    if (!_initialized)
        return;

    if (duty > _max_duty)
        duty = _max_duty;

    ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, channel);
}

/*
 * =============================================================================
 * GET DUTY
 * =============================================================================
 */
uint32_t PWMDimmer::getDuty() const {
    if (!_initialized)
        return 0;
    return ledc_get_duty(LEDC_LOW_SPEED_MODE, channel);
}

/*
 * =============================================================================
 * ON / OFF / TOGGLE
 * =============================================================================
 */
void PWMDimmer::on() {
    setBrightness(100);
}

void PWMDimmer::off() {
    setBrightness(0);
}

void PWMDimmer::toggle() {
    if (isOn()) {
        off();
    } else {
        on();
    }
}

/*
 * =============================================================================
 * FADE FUNCTIONS
 * =============================================================================
 */
void PWMDimmer::fadeTo(uint8_t targetPercent, uint32_t durationMs, bool useGamma) {
    if (!_initialized)
        return;

    if (targetPercent > 100)
        targetPercent = 100;

    uint32_t targetDuty;
    if (useGamma) {
        targetDuty = applyGamma(targetPercent);
    } else {
        targetDuty = (uint32_t)targetPercent * _max_duty / 100;
    }

    ESP_LOGI(TAG, "Fading to %d%% over %lums", targetPercent, durationMs);

    ledc_set_fade_time_and_start(LEDC_LOW_SPEED_MODE, channel, targetDuty, durationMs,
                                 LEDC_FADE_NO_WAIT);

    // Update current brightness after fade starts
    // (Note: actual brightness changes gradually)
    _current_brightness = targetPercent;
}

void PWMDimmer::fadeIn(uint32_t durationMs) {
    setBrightness(0, false);  // Start from 0
    fadeTo(100, durationMs);
}

void PWMDimmer::fadeOut(uint32_t durationMs) {
    fadeTo(0, durationMs);
}

/*
 * =============================================================================
 * SET FREQUENCY
 * =============================================================================
 */
bool PWMDimmer::setFrequency(uint32_t frequency) {
    if (!_initialized)
        return false;

    esp_err_t err = ledc_set_freq(LEDC_LOW_SPEED_MODE, timer, frequency);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set frequency: %s", esp_err_to_name(err));
        return false;
    }

    ESP_LOGI(TAG, "Frequency set to %luHz", frequency);
    return true;
}

/*
 * =============================================================================
 * GAMMA CORRECTION
 * =============================================================================
 */
uint32_t PWMDimmer::applyGamma(uint8_t percent) {
    if (percent > 100)
        percent = 100;

    // Look up gamma-corrected value (0-1304 range)
    uint32_t gammaValue = GAMMA_TABLE_100[percent];

    // Scale to actual maxDuty
    // gammaTable max is ~1304, so scale: duty = gammaValue * maxDuty / 1304
    uint32_t duty = (gammaValue * _max_duty) / 1304;

    return duty;
}
