/*
 * =============================================================================
 * FILE:        devices/smart-socket/main/main.cpp
 * PROJECT:     Smartyy Home
 * AUTHOR:      AbedX69
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    Any ESP32 variant
 * =============================================================================
 *
 * Smart socket — mains switching on protocol v2.
 *
 * NVS, ESP-NOW, pairing, heartbeats and the universal function codes all live
 * in DeviceRuntime. What is here is the relay, the button, and the OUTLET
 * function codes.
 *
 * =============================================================================
 * WIRING
 * =============================================================================
 *
 *     GPIO16  ── relay module IN (active HIGH)
 *     GPIO0   ── momentary button to GND (BOOT button)
 *     GPIO2   ── status LED
 *     GPIO4   ── passive piezo buzzer
 *
 * =============================================================================
 * SAFETY
 * =============================================================================
 *
 * This switches mains. The relay is driven OFF before anything else on boot
 * and again before any reset, so a crash, a reflash or a factory reset leaves
 * the load de-energised rather than in whatever state it happened to be in.
 *
 * =============================================================================
 */

#include <cstdint>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Hardware drivers */
#include "button.h"
#include "buzzer.h"
#include "relay.h"

/* Protocol v2 */
#include "device_runtime.h"
#include "protocol_packet.h"
#include "protocol_types.h"

static const char* TAG = "smart-socket";

/* ─── Configuration ──────────────────────────────────────────────────────── */

static constexpr uint32_t LONG_PRESS_MS       = 3000;
static constexpr uint32_t RESTART_DELAY_MS    = 500;
static constexpr uint32_t MAIN_LOOP_PERIOD_MS = 50;
static constexpr int IDENTIFY_BLINKS          = 5;
static constexpr uint32_t IDENTIFY_BLINK_MS   = 150;
static constexpr uint16_t FW_VERSION          = 0x0200;
static constexpr uint8_t HW_REVISION          = 1;

#ifndef PIN_RELAY
#define PIN_RELAY GPIO_NUM_16
#endif
#ifndef PIN_BTN
#define PIN_BTN GPIO_NUM_0
#endif
#ifndef PIN_BZR
#define PIN_BZR GPIO_NUM_4
#endif
#ifndef PIN_LED
#define PIN_LED GPIO_NUM_2
#endif

/* ─── Hardware ───────────────────────────────────────────────────────────── */

static Relay relay(PIN_RELAY, false); /* activeLow = false: active HIGH */
static Button btn(PIN_BTN);
static Buzzer buzzer(PIN_BZR);

static bool socket_on = false;

/**
 * @brief Switch the load and report it.
 *
 * The single path that touches the relay, so there is one place that could
 * fail to report and let a controller's view drift from reality.
 */
static void setSocket(bool on) {
    socket_on = on;
    relay.set(on);
    gpio_set_level(PIN_LED, on ? 1 : 0);
    DeviceRuntime::instance().notifyStateChanged();
    ESP_LOGI(TAG, "socket %s", on ? "on" : "off");
}

/* ─── Protocol hooks ─────────────────────────────────────────────────────── */

/**
 * @brief STATE_RESPONSE payload for an OUTLET: [on, power_watts float32].
 *
 * Power is reported as zero: there is no metering on this board. An honest
 * zero beats a fabricated figure, and the field exists so a metered revision
 * needs no protocol change.
 */
static uint8_t socketStatus(uint8_t* out, uint8_t max) {
    if (max < 5) {
        return 0;
    }
    out[0] = socket_on ? 1 : 0;
    protoPutF32(out + 1, 0.0f);
    return 5;
}

static AckStatus onSocketCommand(uint16_t src_uid, uint8_t function_code, const uint8_t* params,
                                 uint8_t len) {
    (void)src_uid;
    (void)params;
    (void)len;

    switch (static_cast<FnOutlet>(function_code)) {
        case FnOutlet::ON:
            setSocket(true);
            return AckStatus::OK;

        case FnOutlet::OFF:
            setSocket(false);
            return AckStatus::OK;

        case FnOutlet::TOGGLE:
            setSocket(!socket_on);
            return AckStatus::OK;

        case FnOutlet::READ_POWER:
            /* No metering hardware. Saying so beats inventing a number. */
            return AckStatus::NOT_SUPPORTED;
    }
    return AckStatus::UNKNOWN_FN;
}

/** Blink the status LED. Deliberately does not touch the load. */
static void identify() {
    for (int i = 0; i < IDENTIFY_BLINKS; i++) {
        gpio_set_level(PIN_LED, 1);
        vTaskDelay(pdMS_TO_TICKS(IDENTIFY_BLINK_MS));
        gpio_set_level(PIN_LED, 0);
        vTaskDelay(pdMS_TO_TICKS(IDENTIFY_BLINK_MS));
    }
    gpio_set_level(PIN_LED, socket_on ? 1 : 0);
}

/** De-energise the load before any reset. */
static void shutdown() {
    relay.off();
    gpio_set_level(PIN_LED, 0);
    buzzer.error();
}

/* ─── Local control ──────────────────────────────────────────────────────── */

static void handleButton() {
    btn.update();

    if (btn.isPressed() && btn.getPressedDuration() >= LONG_PRESS_MS) {
        ESP_LOGW(TAG, "long press - factory reset");
        shutdown();
        PairingAgent::instance().unpair();
        vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
        esp_restart();
        return;
    }

    if (btn.wasPressed()) {
        buzzer.click();
        setSocket(!socket_on);
    }
}

/* ─── Entry point ────────────────────────────────────────────────────────── */

extern "C" void app_main(void) {
    /* Relay first, and off first: this board switches mains, and every other
     * failure is preferable to booting with the load live. */
    relay.init();
    relay.off();

    gpio_config_t led = {};
    led.pin_bit_mask  = 1ULL << PIN_LED;
    led.mode          = GPIO_MODE_OUTPUT;
    gpio_config(&led);
    gpio_set_level(PIN_LED, 0);

    btn.init();
    buzzer.init();

    DeviceRuntimeConfig cfg;
    cfg.type        = DeviceType::OUTLET;
    cfg.fw_version  = FW_VERSION;
    cfg.hw_revision = HW_REVISION;
    cfg.on_command  = onSocketCommand;
    cfg.status      = socketStatus;
    cfg.on_identify = identify;
    cfg.on_shutdown = shutdown;

    if (DeviceRuntime::instance().begin(cfg) != ESP_OK) {
        ESP_LOGE(TAG, "runtime failed to start");
        return;
    }

    if (DeviceRuntime::instance().isSeekingPairing()) {
        ESP_LOGW(TAG, "unpaired - announcing. The button still works.");
        buzzer.chirp();
    } else {
        buzzer.success();
    }

    while (true) {
        DeviceRuntime::instance().tick();
        handleButton();

        if (DeviceRuntime::instance().rebootPending()) {
            ESP_LOGW(TAG, "restarting");
            vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
            esp_restart();
        }

        vTaskDelay(pdMS_TO_TICKS(MAIN_LOOP_PERIOD_MS));
    }
}
