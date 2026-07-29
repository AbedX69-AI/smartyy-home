/*
 * =============================================================================
 * FILE:        devices/sensor-node/main/main.cpp
 * PROJECT:     Smartyy Home
 * AUTHOR:      AbedX69
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    ESP32
 * =============================================================================
 *
 * Sensor node — temperature, humidity, motion and light on protocol v2.
 *
 * =============================================================================
 * THE BUG THIS PORT FIXES
 * =============================================================================
 *
 * v1 sent humidity as a BIG-endian uint16 in hundredths of a percent, while
 * the receiving side decoded four bytes as a little-endian float. Temperature
 * went out as int16 REPORT_TEMP while listeners cached float
 * REPORT_TEMPERATURE. Neither mismatch produced an error — the readings were
 * simply wrong, quietly, forever.
 *
 * v2 carries both as IEEE-754 float32, little-endian, end to end, and there is
 * exactly one way to write them: protoPutF32(). See
 * docs/architecture/decisions/0002-float32-sensor-values.md.
 *
 * =============================================================================
 * WIRING
 * =============================================================================
 *
 *     GPIO9   ── momentary button to GND (BOOT button)
 *     GPIO4   ── passive piezo buzzer
 *     I2C     ── AHT10/BME280 (see readSensor(), currently simulated)
 *
 * =============================================================================
 * POWER
 * =============================================================================
 *
 * This is the device heartbeat suppression exists for. A sensor in a stable
 * room reports the same reading indefinitely; after five identical beats it
 * goes quiet and stops spending radio time until something actually changes.
 *
 * =============================================================================
 */

#include <cstdint>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Hardware drivers */
#include "button.h"
#include "buzzer.h"

/* Protocol v2 */
#include "device_runtime.h"
#include "protocol_packet.h"
#include "protocol_types.h"

static const char* TAG = "sensor-node";

/* ─── Configuration ──────────────────────────────────────────────────────── */

static constexpr uint32_t SENSOR_READ_PERIOD_MS = 10000;
static constexpr uint32_t LONG_PRESS_MS         = 3000;
static constexpr uint32_t RESTART_DELAY_MS      = 500;
static constexpr uint32_t MAIN_LOOP_PERIOD_MS   = 50;
static constexpr uint16_t FW_VERSION            = 0x0200;
static constexpr uint8_t HW_REVISION            = 1;

/* Simulation bounds until real I2C sensors are wired. */
static constexpr float SIM_TEMP_MIN_C   = 15.0f;
static constexpr float SIM_TEMP_MAX_C   = 32.0f;
static constexpr float SIM_HUMIDITY_MIN = 30.0f;
static constexpr float SIM_HUMIDITY_MAX = 80.0f;

/**
 * How much a reading must move before it counts as a change.
 *
 * Without this, sensor noise in the last decimal place would defeat heartbeat
 * suppression entirely: every beat would differ, nothing would ever go quiet,
 * and a battery node would report every two minutes forever.
 */
static constexpr float TEMP_EPSILON     = 0.2f;
static constexpr float HUMIDITY_EPSILON = 1.0f;

#ifndef PIN_BTN
#define PIN_BTN GPIO_NUM_9
#endif
#ifndef PIN_BZR
#define PIN_BZR GPIO_NUM_4
#endif

/* ─── Hardware ───────────────────────────────────────────────────────────── */

static Button btn(PIN_BTN);
static Buzzer buzzer(PIN_BZR);

/* ─── Readings ───────────────────────────────────────────────────────────── */

static float current_temp     = 22.0f;
static float current_humidity = 55.0f;
static bool motion_detected   = false;
static uint8_t light_level    = 50;

/* What was last reported, for change detection. */
static float reported_temp     = -999.0f;
static float reported_humidity = -999.0f;

static int64_t last_read_us = 0;

static float clampf(float v, float lo, float hi) {
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

/**
 * @brief Take a reading.
 *
 * Simulated drift for now.
 * TODO: replace the body with a real I2C read:
 *       aht10_read(&current_temp, &current_humidity);
 */
static void readSensor() {
    const float td = (static_cast<float>(esp_random() % 200) - 100) / 200.0f;
    const float hd = (static_cast<float>(esp_random() % 200) - 100) / 100.0f;

    current_temp     = clampf(current_temp + td, SIM_TEMP_MIN_C, SIM_TEMP_MAX_C);
    current_humidity = clampf(current_humidity + hd, SIM_HUMIDITY_MIN, SIM_HUMIDITY_MAX);

    /*
     * Only wake the network for a change big enough to matter. The heartbeat
     * would otherwise treat 22.03 -> 22.04 as news and never fall silent.
     */
    const float dt     = current_temp - reported_temp;
    const float dh     = current_humidity - reported_humidity;
    const bool changed = (dt > TEMP_EPSILON || dt < -TEMP_EPSILON) ||
                         (dh > HUMIDITY_EPSILON || dh < -HUMIDITY_EPSILON);

    if (changed) {
        reported_temp     = current_temp;
        reported_humidity = current_humidity;
        DeviceRuntime::instance().notifyStateChanged();
        ESP_LOGI(TAG, "%.1f C, %.0f %%RH", current_temp, current_humidity);
    }
}

/* ─── Protocol hooks ─────────────────────────────────────────────────────── */

/**
 * @brief STATE_RESPONSE payload for a SENSOR.
 *
 * Layout is fixed by protocol_types.h:
 *
 *     [0..3] temperature  float32 LE
 *     [4..7] humidity     float32 LE
 *     [8]    motion 0/1
 *     [9]    light level 0-100
 *
 * The automation engine indexes these offsets directly when evaluating
 * TEMP_ABOVE and friends, so the order is not ours to change locally.
 */
static uint8_t sensorStatus(uint8_t* out, uint8_t max) {
    if (max < 10) {
        return 0;
    }
    protoPutF32(out + 0, current_temp);
    protoPutF32(out + 4, current_humidity);
    out[8] = motion_detected ? 1 : 0;
    out[9] = light_level;
    return 10;
}

static AckStatus onSensorCommand(uint16_t src_uid, uint8_t function_code, const uint8_t* params,
                                 uint8_t len) {
    (void)src_uid;
    (void)params;
    (void)len;

    switch (static_cast<FnSensor>(function_code)) {
        case FnSensor::READ_TEMPERATURE:
        case FnSensor::READ_HUMIDITY:
        case FnSensor::READ_MOTION:
        case FnSensor::READ_LIGHT_LEVEL:
            /*
             * Every reading already travels in the STATE_RESPONSE payload, and
             * QUERY_STATE is handled by the runtime. Taking a fresh reading and
             * reporting it is a better answer than a partial reply that omits
             * everything else.
             */
            readSensor();
            DeviceRuntime::instance().notifyStateChanged();
            return AckStatus::OK;

        case FnSensor::READ_CO2:
        case FnSensor::READ_PRESSURE:
            /* No such sensor on this board. */
            return AckStatus::NOT_SUPPORTED;

        case FnSensor::REPORT_CLIMATE:
        case FnSensor::REPORT_MOTION:
        case FnSensor::REPORT_LIGHT:
            /* Outbound codes. A sensor receiving one means a controller is
             * confused about which way the data flows. */
            return AckStatus::UNKNOWN_FN;
    }
    return AckStatus::UNKNOWN_FN;
}

static void identify() {
    for (int i = 0; i < 3; i++) {
        buzzer.chirp();
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

/* ─── Local control ──────────────────────────────────────────────────────── */

static void handleButton() {
    btn.update();

    if (btn.isPressed() && btn.getPressedDuration() >= LONG_PRESS_MS) {
        ESP_LOGW(TAG, "long press - factory reset");
        buzzer.error();
        PairingAgent::instance().unpair();
        vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
        esp_restart();
        return;
    }

    if (btn.wasPressed()) {
        /* A press means "tell me now", which is also how a human confirms the
         * node is alive without waiting out a suppression window. */
        buzzer.click();
        readSensor();
        DeviceRuntime::instance().notifyStateChanged();
    }
}

/* ─── Entry point ────────────────────────────────────────────────────────── */

extern "C" void app_main(void) {
    btn.init();
    buzzer.init();

    DeviceRuntimeConfig cfg;
    cfg.type        = DeviceType::SENSOR;
    cfg.fw_version  = FW_VERSION;
    cfg.hw_revision = HW_REVISION;
    cfg.on_command  = onSensorCommand;
    cfg.status      = sensorStatus;
    cfg.on_identify = identify;

    if (DeviceRuntime::instance().begin(cfg) != ESP_OK) {
        ESP_LOGE(TAG, "runtime failed to start");
        return;
    }

    if (DeviceRuntime::instance().isSeekingPairing()) {
        ESP_LOGW(TAG, "unpaired - announcing");
        buzzer.chirp();
    } else {
        buzzer.success();
    }

    readSensor();

    while (true) {
        DeviceRuntime::instance().tick();
        handleButton();

        const int64_t now = esp_timer_get_time();
        if (now - last_read_us >= static_cast<int64_t>(SENSOR_READ_PERIOD_MS) * 1000) {
            last_read_us = now;
            readSensor();
        }

        if (DeviceRuntime::instance().rebootPending()) {
            ESP_LOGW(TAG, "restarting");
            vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
            esp_restart();
        }

        vTaskDelay(pdMS_TO_TICKS(MAIN_LOOP_PERIOD_MS));
    }
}
