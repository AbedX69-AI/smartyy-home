/*
 * =============================================================================
 * FILE:        devices/smart-light/main/main.cpp
 * PROJECT:     Smartyy Home
 * AUTHOR:      AbedX69
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    Seeed XIAO ESP32-C6
 * =============================================================================
 *
 * Smart light — dimmable PWM lighting on protocol v2.
 *
 * Almost everything a device firmware used to carry — NVS, ESP-NOW, transport
 * registration, pairing, heartbeats, PING/IDENTIFY/REBOOT/FACTORY_RESET — now
 * lives in DeviceRuntime. What is left here is what actually makes this a
 * light: a dimmer, a button, and the LIGHT function codes.
 *
 * =============================================================================
 * WIRING
 * =============================================================================
 *
 *     GPIO15  ── gate of an IRLB8721 (or similar logic-level MOSFET) ── strip
 *     GPIO9   ── momentary button to GND (BOOT button, internal pull-up)
 *     GPIO4   ── passive piezo buzzer
 *
 * Override at build time with -DPIN_PWM=..., -DPIN_BTN=..., -DPIN_BZR=...
 *
 * =============================================================================
 * BEHAVIOUR
 * =============================================================================
 *
 *     short press   toggle on/off
 *     long  press   factory reset: forget the UID and start announcing again
 *
 * On first boot the light has no UID, so it announces itself every few seconds
 * until a controller pairs it. It is fully usable by button in the meantime —
 * a light that will not switch on until it has met a controller would be a bad
 * light.
 *
 * =============================================================================
 */

#include <algorithm>
#include <cstdint>

#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Hardware drivers */
#include "button.h"
#include "buzzer.h"
#include "pwm_dimmer.h"

/* Protocol v2 */
#include "device_runtime.h"
#include "protocol_types.h"

static const char* TAG = "smart-light";

/* ─── Configuration ──────────────────────────────────────────────────────── */

/*
 * Brightness is a percentage everywhere: 0-100 on the wire, and 0-100 is also
 * PWMDimmer's native unit. v1 carried 0-255 and converted at every boundary,
 * which is one more place to get a rounding wrong for no benefit.
 */
static constexpr uint8_t LEVEL_MAX            = 100;
static constexpr uint32_t LONG_PRESS_MS       = 3000;
static constexpr uint32_t RESTART_DELAY_MS    = 500;
static constexpr uint32_t MAIN_LOOP_PERIOD_MS = 50;
static constexpr int IDENTIFY_BLINKS          = 5;
static constexpr uint32_t IDENTIFY_BLINK_MS   = 150;
static constexpr uint16_t FW_VERSION          = 0x0200; /* 2.0 */
static constexpr uint8_t HW_REVISION          = 1;

#ifndef PIN_PWM
#define PIN_PWM GPIO_NUM_15
#endif
#ifndef PIN_BTN
#define PIN_BTN GPIO_NUM_9
#endif
#ifndef PIN_BZR
#define PIN_BZR GPIO_NUM_4
#endif

/* ─── Hardware ───────────────────────────────────────────────────────────── */

static PWMDimmer dimmer(PIN_PWM, LEDC_CHANNEL_0, LEDC_TIMER_0);
static Button btn(PIN_BTN);
static Buzzer buzzer(PIN_BZR);

/* ─── Light state ────────────────────────────────────────────────────────── */

static bool light_on       = false;
static uint8_t light_level = LEVEL_MAX;

/* Colour is tracked but not driven: this build is a single-channel dimmer.
 * It is reported so a controller recording a mode captures what it was told,
 * and an RGB build can drive it without a protocol change. */
static uint8_t light_r = 255;
static uint8_t light_g = 255;
static uint8_t light_b = 255;

/**
 * @brief Apply a state to the dimmer and tell the network about it.
 *
 * Every path that changes the light goes through here, so there is exactly one
 * place that could forget to report — which is how a controller's view drifts
 * out of step with the hardware.
 */
static void setLight(bool on, uint8_t level) {
    light_on    = on;
    light_level = std::min<uint8_t>(level, LEVEL_MAX);
    dimmer.setBrightness(on ? light_level : 0);
    DeviceRuntime::instance().notifyStateChanged();
    ESP_LOGI(TAG, "light %s at %u%%", on ? "on" : "off", light_level);
}

/* ─── Protocol hooks ─────────────────────────────────────────────────────── */

/**
 * @brief STATE_RESPONSE payload for a LIGHT.
 *
 * Layout is fixed by protocol_types.h: [on, brightness, r, g, b, colour_temp].
 * The mode engine parses exactly this to record a scene, so the order is not
 * ours to change locally.
 */
static uint8_t lightStatus(uint8_t* out, uint8_t max) {
    if (max < 6) {
        return 0;
    }
    out[0] = light_on ? 1 : 0;
    out[1] = light_level;
    out[2] = light_r;
    out[3] = light_g;
    out[4] = light_b;
    out[5] = 50; /* colour temperature, mid-scale on a single-channel build */
    return 6;
}

/** Handle the LIGHT function codes. Universal codes never reach here. */
static AckStatus onLightCommand(uint16_t src_uid, uint8_t function_code, const uint8_t* params,
                                uint8_t len) {
    (void)src_uid;

    switch (static_cast<FnLight>(function_code)) {
        case FnLight::ON:
            setLight(true, light_level);
            return AckStatus::OK;

        case FnLight::OFF:
            setLight(false, light_level);
            return AckStatus::OK;

        case FnLight::TOGGLE:
            setLight(!light_on, light_level);
            return AckStatus::OK;

        case FnLight::SET_BRIGHTNESS: {
            if (len < 1) {
                return AckStatus::BAD_PARAMS;
            }
            const uint8_t pct = std::min<uint8_t>(params[0], LEVEL_MAX);
            /* Setting a brightness implies turning on; a controller that means
             * "off" says OFF, and 0% is a legitimate way to say the same. */
            setLight(pct > 0, pct);
            return AckStatus::OK;
        }

        case FnLight::SET_LEVEL_RGB: {
            if (len < 4) {
                return AckStatus::BAD_PARAMS;
            }
            light_r           = params[1];
            light_g           = params[2];
            light_b           = params[3];
            const uint8_t pct = std::min<uint8_t>(params[0], LEVEL_MAX);
            setLight(pct > 0, pct);
            return AckStatus::OK;
        }

        case FnLight::SET_RGB:
            if (len < 3) {
                return AckStatus::BAD_PARAMS;
            }
            light_r = params[0];
            light_g = params[1];
            light_b = params[2];
            DeviceRuntime::instance().notifyStateChanged();
            return AckStatus::OK;

        case FnLight::FADE_TO: {
            if (len < 3) {
                return AckStatus::BAD_PARAMS;
            }
            const uint8_t pct = std::min<uint8_t>(params[0], LEVEL_MAX);
            const uint16_t ms = static_cast<uint16_t>(params[1] | (params[2] << 8));
            dimmer.fadeTo(pct, ms);
            light_on    = pct > 0;
            light_level = pct;
            DeviceRuntime::instance().notifyStateChanged();
            return AckStatus::OK;
        }

        case FnLight::SET_COLOR_TEMP:
            /* Accepted and acknowledged, but a single-channel dimmer cannot
             * act on it. NOT_SUPPORTED tells the controller the truth rather
             * than silently pretending. */
            return AckStatus::NOT_SUPPORTED;
    }
    return AckStatus::UNKNOWN_FN;
}

/** Blink so a human can find this light in a room full of them. */
static void identify() {
    const bool was_on       = light_on;
    const uint8_t was_level = light_level;

    for (int i = 0; i < IDENTIFY_BLINKS; i++) {
        dimmer.setBrightness(LEVEL_MAX);
        vTaskDelay(pdMS_TO_TICKS(IDENTIFY_BLINK_MS));
        dimmer.setBrightness(0);
        vTaskDelay(pdMS_TO_TICKS(IDENTIFY_BLINK_MS));
    }
    dimmer.setBrightness(was_on ? was_level : 0);
}

/** Leave the hardware in a safe state before a reset. */
static void shutdown() {
    dimmer.setBrightness(0);
    buzzer.error();
}

/* ─── Local control ──────────────────────────────────────────────────────── */

/**
 * @brief The button.
 *
 * Deliberately independent of the network: a light must work when the
 * controller is unplugged, unpaired, or has never existed.
 */
static void handleButton() {
    btn.update();

    /*
     * Long press is detected while the button is still down, not on release.
     * Waiting for release would mean holding it forever with no feedback, and
     * the user has no way to tell whether the reset registered.
     */
    if (btn.isPressed() && btn.getPressedDuration() >= LONG_PRESS_MS) {
        ESP_LOGW(TAG, "long press - factory reset");
        buzzer.error();
        PairingAgent::instance().unpair();
        vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
        esp_restart();
        return;
    }

    if (btn.wasPressed()) {
        buzzer.click();
        setLight(!light_on, light_level);
    }
}

/* ─── Entry point ────────────────────────────────────────────────────────── */

extern "C" void app_main(void) {
    dimmer.init();
    btn.init();
    buzzer.init();
    dimmer.setBrightness(0);

    DeviceRuntimeConfig cfg;
    cfg.type        = DeviceType::LIGHT;
    cfg.fw_version  = FW_VERSION;
    cfg.hw_revision = HW_REVISION;
    cfg.on_command  = onLightCommand;
    cfg.status      = lightStatus;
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

        /* The runtime never resets inside a receive callback - the ACK has not
         * gone out yet at that point. It flags the request and we act on it
         * here, once the reply is on its way. */
        if (DeviceRuntime::instance().rebootPending()) {
            ESP_LOGW(TAG, "restarting");
            vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
            esp_restart();
        }

        vTaskDelay(pdMS_TO_TICKS(MAIN_LOOP_PERIOD_MS));
    }
}
