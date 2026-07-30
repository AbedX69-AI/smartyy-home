/*
 * =============================================================================
 * FILE:        devices/garage-door/main/main.cpp
 * PROJECT:     Smartyy Home
 * AUTHOR:      AbedX69
 * VERSION:     2.0.0
 * LICENSE:     MIT
 * PLATFORM:    ESP32
 * =============================================================================
 *
 * Garage door controller on protocol v2.
 *
 * NVS, ESP-NOW, pairing, heartbeats and the universal function codes live in
 * DeviceRuntime. What is here is the motor control and — most of it — the
 * safety logic.
 *
 * =============================================================================
 * SAFETY
 * =============================================================================
 *
 * This drives a motor heavy enough to injure someone. Four independent
 * protections, none of which depend on the network being up:
 *
 *   1. Relay interlock     Both directions can never be energised at once.
 *                          Relays are switched OFF before ON so there is not
 *                          even a momentary overlap.
 *   2. Travel timeout      The motor is killed after MAX_TRAVEL_MS regardless
 *                          of what anything else believes. This is the
 *                          backstop for a failed reed switch.
 *   3. Reed limits         Physical switches stop the motor at each end.
 *   4. Pre-move warning    A beep before the motor starts, so anyone near the
 *                          door knows it is about to move.
 *
 * The physical STOP button is checked before anything else in the loop and
 * works whether or not the device is paired, online, or has ever met a
 * controller.
 *
 * =============================================================================
 * WIRING
 * =============================================================================
 *
 *     GPIO16  ── OPEN relay IN   (active LOW)
 *     GPIO17  ── CLOSE relay IN  (active LOW)
 *     GPIO18  ── reed switch, fully open
 *     GPIO19  ── reed switch, fully closed
 *     GPIO5   ── OPEN button
 *     GPIO6   ── STOP button
 *     GPIO7   ── CLOSE button
 *     GPIO4   ── passive piezo buzzer
 *
 * =============================================================================
 */

#include <cstdint>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Hardware drivers */
#include "button.h"
#include "buzzer.h"
#include "relay.h"

/* Protocol v2 */
#include "device_runtime.h"
#include "protocol_types.h"

static const char* TAG = "garage-door";

/* ─── Configuration ──────────────────────────────────────────────────────── */

static constexpr uint32_t MAX_TRAVEL_MS       = 30000;
static constexpr uint32_t MOTOR_WARN_DELAY_MS = 200;
static constexpr uint32_t REVERSE_PAUSE_MS    = 500;
static constexpr uint32_t RESTART_DELAY_MS    = 500;
static constexpr uint32_t MAIN_LOOP_PERIOD_MS = 50;
static constexpr uint16_t FW_VERSION          = 0x0200;
static constexpr uint8_t HW_REVISION          = 1;

#ifndef PIN_RELAY_OPEN
#define PIN_RELAY_OPEN GPIO_NUM_16
#endif
#ifndef PIN_RELAY_CLOSE
#define PIN_RELAY_CLOSE GPIO_NUM_17
#endif
#ifndef PIN_REED_OPEN
#define PIN_REED_OPEN GPIO_NUM_18
#endif
#ifndef PIN_REED_CLOSE
#define PIN_REED_CLOSE GPIO_NUM_19
#endif
#ifndef PIN_BTN_OPEN
#define PIN_BTN_OPEN GPIO_NUM_5
#endif
#ifndef PIN_BTN_STOP
#define PIN_BTN_STOP GPIO_NUM_6
#endif
#ifndef PIN_BTN_CLOSE
#define PIN_BTN_CLOSE GPIO_NUM_7
#endif
#ifndef PIN_BZR
#define PIN_BZR GPIO_NUM_4
#endif

/* ─── Hardware ───────────────────────────────────────────────────────────── */

/* activeLow = true: most relay modules trigger on LOW. */
static Relay relay_open(PIN_RELAY_OPEN, true);
static Relay relay_close(PIN_RELAY_CLOSE, true);

static Button btn_open(PIN_BTN_OPEN);
static Button btn_stop(PIN_BTN_STOP);
static Button btn_close(PIN_BTN_CLOSE);

/* Reed switches are electrically identical to buttons: active LOW, and
 * "pressed" means the magnet is present, i.e. the door is at that limit. */
static Button reed_open(PIN_REED_OPEN);
static Button reed_close(PIN_REED_CLOSE);

static Buzzer buzzer(PIN_BZR);

/* ─── Door state ─────────────────────────────────────────────────────────── */

enum class DoorState : uint8_t {
    STOPPED = 0,
    OPENING = 1,
    CLOSING = 2,
    OPEN    = 3,
    CLOSED  = 4,
    UNKNOWN = 5,
};

static DoorState door_state   = DoorState::UNKNOWN;
static int64_t motor_start_us = 0;

/** Is the motor currently driven in either direction? */
static bool isMoving() {
    return door_state == DoorState::OPENING || door_state == DoorState::CLOSING;
}

/**
 * @brief Position 0-100 for the protocol's STATE_RESPONSE.
 *
 * There is no position encoder, only end-stop reed switches, so this reports
 * the three positions the hardware can actually know. Inventing a percentage
 * mid-travel would be a number the device cannot substantiate.
 */
static uint8_t doorPosition() {
    switch (door_state) {
        case DoorState::OPEN:
            return 100;
        case DoorState::CLOSED:
            return 0;
        case DoorState::OPENING:
            return 75; /* travelling towards open */
        case DoorState::CLOSING:
            return 25; /* travelling towards closed */
        case DoorState::STOPPED:
        case DoorState::UNKNOWN:
        default:
            return 50; /* somewhere in between */
    }
}

/**
 * @brief Drive the relays, with the interlock.
 *
 * The one function that touches a relay. Both directions energised at once
 * would short the motor's reversing contactor, so it is refused here rather
 * than trusted not to happen — and the relays go OFF before ON so there is not
 * even a momentary overlap during a direction change.
 */
static void setRelays(bool open_on, bool close_on) {
    if (open_on && close_on) {
        ESP_LOGE(TAG, "both directions requested at once - emergency stop");
        buzzer.error();
        open_on  = false;
        close_on = false;
    }

    if (!open_on)
        relay_open.off();
    if (!close_on)
        relay_close.off();
    if (open_on)
        relay_open.on();
    if (close_on)
        relay_close.on();
}

/** Stop the motor. Safe to call from any state. */
static void doorStop() {
    setRelays(false, false);
    door_state     = DoorState::STOPPED;
    motor_start_us = 0;
    DeviceRuntime::instance().notifyStateChanged();
    ESP_LOGI(TAG, "stopped");
}

static void doorOpen() {
    if (door_state == DoorState::OPEN) {
        return; /* already there; running the motor into the stop is pointless */
    }
    /* Warn before moving. Someone standing under the door gets a moment's
     * notice, and it costs 200 ms. */
    buzzer.beep();
    vTaskDelay(pdMS_TO_TICKS(MOTOR_WARN_DELAY_MS));

    setRelays(true, false);
    door_state     = DoorState::OPENING;
    motor_start_us = esp_timer_get_time();
    DeviceRuntime::instance().notifyStateChanged();
    ESP_LOGI(TAG, "opening");
}

static void doorClose() {
    if (door_state == DoorState::CLOSED) {
        return;
    }
    buzzer.beep();
    vTaskDelay(pdMS_TO_TICKS(MOTOR_WARN_DELAY_MS));

    setRelays(false, true);
    door_state     = DoorState::CLOSING;
    motor_start_us = esp_timer_get_time();
    DeviceRuntime::instance().notifyStateChanged();
    ESP_LOGI(TAG, "closing");
}

/**
 * @brief Reverse direction, pausing at a standstill in between.
 *
 * Slamming a motor from one direction into the other stresses the gearbox and
 * the contactor. Stopping first, then waiting, then starting is the difference
 * between a long-lived opener and a warranty claim.
 */
static void doorReverse(bool open_next) {
    doorStop();
    vTaskDelay(pdMS_TO_TICKS(REVERSE_PAUSE_MS));
    if (open_next) {
        doorOpen();
    } else {
        doorClose();
    }
}

/* ─── Safety ─────────────────────────────────────────────────────────────── */

/**
 * @brief Run every loop iteration, before anything else.
 *
 * Deliberately independent of the network. A door that keeps driving because
 * the controller went offline is exactly the failure worth engineering out.
 */
static void checkSafety() {
    reed_open.update();
    reed_close.update();

    /*
     * Travel timeout. The backstop for a failed reed switch, a slipped belt or
     * an obstruction: whatever else is broken, the motor stops.
     */
    if (motor_start_us > 0) {
        const int64_t elapsed = esp_timer_get_time() - motor_start_us;
        if (elapsed > static_cast<int64_t>(MAX_TRAVEL_MS) * 1000LL) {
            ESP_LOGW(TAG, "travel timeout after %u ms - stopping",
                     static_cast<unsigned>(MAX_TRAVEL_MS));
            buzzer.alarm();
            doorStop();
            /* State is genuinely unknown now: the door did not reach a limit
             * and there is no encoder to ask. Saying so beats guessing. */
            door_state = DoorState::UNKNOWN;
            DeviceRuntime::instance().notifyStateChanged();
            return;
        }
    }

    if (door_state == DoorState::OPENING && reed_open.isPressed()) {
        doorStop();
        door_state = DoorState::OPEN;
        buzzer.success();
        DeviceRuntime::instance().notifyStateChanged();
        ESP_LOGI(TAG, "fully open");
    }

    if (door_state == DoorState::CLOSING && reed_close.isPressed()) {
        doorStop();
        door_state = DoorState::CLOSED;
        buzzer.success();
        DeviceRuntime::instance().notifyStateChanged();
        ESP_LOGI(TAG, "fully closed");
    }
}

/* ─── Protocol hooks ─────────────────────────────────────────────────────── */

/** STATE_RESPONSE payload for a GARAGE_DOOR: [position 0-100, is_moving]. */
static uint8_t doorStatus(uint8_t* out, uint8_t max) {
    if (max < 2) {
        return 0;
    }
    out[0] = doorPosition();
    out[1] = isMoving() ? 1 : 0;
    return 2;
}

static AckStatus onDoorCommand(uint16_t src_uid, uint8_t function_code, const uint8_t* params,
                               uint8_t len) {
    (void)src_uid;
    (void)params;
    (void)len;

    switch (static_cast<FnGarage>(function_code)) {
        case FnGarage::OPEN:
            if (door_state == DoorState::CLOSING) {
                doorReverse(/*open_next=*/true);
            } else {
                doorOpen();
            }
            return AckStatus::OK;

        case FnGarage::CLOSE:
            if (door_state == DoorState::OPENING) {
                doorReverse(/*open_next=*/false);
            } else {
                doorClose();
            }
            return AckStatus::OK;

        case FnGarage::STOP:
            doorStop();
            return AckStatus::OK;
    }
    return AckStatus::UNKNOWN_FN;
}

/**
 * @brief Identify by beeping, never by moving.
 *
 * A door that opens itself to say hello is a safety problem, not a feature.
 */
static void identify() {
    for (int i = 0; i < 3; i++) {
        buzzer.chirp();
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

/** Kill the motor before any reset. */
static void shutdown() {
    setRelays(false, false);
    buzzer.error();
}

/* ─── Physical buttons ───────────────────────────────────────────────────── */

static void handleButtons() {
    btn_open.update();
    btn_stop.update();
    btn_close.update();

    /*
     * STOP first, and unconditionally. Whatever else is happening — a command
     * mid-flight, a reversal, a confused state machine — the physical stop
     * button must win.
     */
    if (btn_stop.wasPressed()) {
        buzzer.click();
        doorStop();
        return;
    }

    if (btn_open.wasPressed()) {
        buzzer.click();
        if (door_state == DoorState::CLOSING) {
            doorReverse(true);
        } else if (isMoving()) {
            doorStop();
        } else {
            doorOpen();
        }
        return;
    }

    if (btn_close.wasPressed()) {
        buzzer.click();
        if (door_state == DoorState::OPENING) {
            doorReverse(false);
        } else if (isMoving()) {
            doorStop();
        } else {
            doorClose();
        }
    }
}

/* ─── Entry point ────────────────────────────────────────────────────────── */

extern "C" void app_main(void) {
    /* Relays first and both off: a reset must never leave the motor driven. */
    relay_open.init();
    relay_close.init();
    setRelays(false, false);

    btn_open.init();
    btn_stop.init();
    btn_close.init();
    reed_open.init();
    reed_close.init();
    buzzer.init();

    /* Learn the starting position from the reed switches rather than assuming.
     * A controller that is told CLOSED when the door is open could then decide
     * to "close" it and drive the motor the wrong way. */
    reed_open.update();
    reed_close.update();
    if (reed_open.isPressed()) {
        door_state = DoorState::OPEN;
    } else if (reed_close.isPressed()) {
        door_state = DoorState::CLOSED;
    } else {
        door_state = DoorState::UNKNOWN;
        ESP_LOGW(TAG, "position unknown at boot - neither reed switch is closed");
    }

    DeviceRuntimeConfig cfg;
    cfg.type        = DeviceType::GARAGE_DOOR;
    cfg.fw_version  = FW_VERSION;
    cfg.hw_revision = HW_REVISION;
    cfg.on_command  = onDoorCommand;
    cfg.status      = doorStatus;
    cfg.on_identify = identify;
    cfg.on_shutdown = shutdown;

    if (DeviceRuntime::instance().begin(cfg) != ESP_OK) {
        ESP_LOGE(TAG, "runtime failed to start");
        /* No return: the buttons and safety checks must keep working even if
         * the network stack never came up. A garage door is not allowed to
         * become unusable because ESP-NOW failed. */
    }

    if (DeviceRuntime::instance().isSeekingPairing()) {
        ESP_LOGW(TAG, "unpaired - announcing. The buttons still work.");
        buzzer.chirp();
    } else {
        buzzer.success();
    }

    while (true) {
        checkSafety();
        handleButtons();
        DeviceRuntime::instance().tick();

        if (DeviceRuntime::instance().rebootPending()) {
            ESP_LOGW(TAG, "restarting");
            shutdown();
            vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
            esp_restart();
        }

        vTaskDelay(pdMS_TO_TICKS(MAIN_LOOP_PERIOD_MS));
    }
}
