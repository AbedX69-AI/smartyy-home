/*
 * =============================================================================
 * FILE:        main.cpp
 * PROJECT:     system-test
 * DESCRIPTION: On-hardware integration check for protocol v2.
 * =============================================================================
 *
 * The host suite in tests/host covers the logic. This covers the parts it
 * cannot: real radios, real NVS, real timing, and three boards actually
 * finding each other.
 *
 * Flash two or three boards, one per role:
 *
 *   Board A: CONTROLLER — pairs whatever announces itself, then drives it.
 *   Board B: LIGHT      — takes ON/OFF/TOGGLE/SET_BRIGHTNESS, blinks the LED.
 *   Board C: SENSOR     — reports a drifting temperature every 10 s.
 *
 * Select a role at build time:
 *
 *     idf.py -DSYS_TEST_ROLE=CONTROLLER build
 *     idf.py -DSYS_TEST_ROLE=LIGHT build       (default)
 *     idf.py -DSYS_TEST_ROLE=SENSOR build
 *
 * WHAT TO EXPECT:
 *   1. Devices boot unpaired and announce every 3 s.
 *   2. The controller logs each candidate and pairs it, assigning a UID.
 *   3. Paired devices stop announcing and start heartbeating.
 *   4. The controller toggles the light every 10 s and logs its state.
 *   5. The sensor's readings appear on the controller unsolicited.
 *   6. Unplug a board — the controller marks it offline within ~30 s.
 *
 * Most of this file is the light and sensor behaviour. The protocol,
 * discovery, pairing, retries and transport fallback are all DeviceRuntime's
 * job, which is the point: if this file were long, something would be wrong.
 * =============================================================================
 */

#include <cstdio>
#include <cstring>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "device_directory.h"
#include "device_runtime.h"
#include "pairing.h"
#include "protocol.h"
#include "protocol_packet.h"

static const char* TAG = "SysTest";

/* ─── Role selection ─────────────────────────────────────────────────────── */

#if !defined(SYS_TEST_CONTROLLER) && !defined(SYS_TEST_LIGHT) && !defined(SYS_TEST_SENSOR)
#define SYS_TEST_LIGHT
#endif

#ifndef LED_PIN
#define LED_PIN 2 /* Generic ESP32 devkit onboard LED */
#endif

static constexpr uint16_t FW_VERSION = 0x0200;
static constexpr uint8_t HW_REVISION = 1;
static constexpr uint32_t TICK_MS    = 10000;

/* ─── Light ──────────────────────────────────────────────────────────────── */

#if defined(SYS_TEST_LIGHT)

static bool light_on       = false;
static uint8_t light_level = 0;

static void applyLed() {
    gpio_set_level(static_cast<gpio_num_t>(LED_PIN), light_on ? 1 : 0);
}

static void initLed() {
    gpio_config_t io = {};
    io.pin_bit_mask  = (1ULL << LED_PIN);
    io.mode          = GPIO_MODE_OUTPUT;
    gpio_config(&io);
    applyLed();
}

static AckStatus onLightCommand(uint16_t src_uid, uint8_t function_code, const uint8_t* params,
                                uint8_t len) {
    (void)src_uid;

    switch (static_cast<FnLight>(function_code)) {
        case FnLight::ON:
            light_on = true;
            break;

        case FnLight::OFF:
            light_on = false;
            break;

        case FnLight::TOGGLE:
            light_on = !light_on;
            break;

        case FnLight::SET_BRIGHTNESS:
            if (len < 1 || params[0] > 100) {
                return AckStatus::BAD_PARAMS;
            }
            light_level = params[0];
            light_on    = light_level > 0;
            break;

        default:
            return AckStatus::NOT_SUPPORTED;
    }

    applyLed();
    ESP_LOGI(TAG, "light -> %s (%u%%)", light_on ? "ON" : "OFF", light_level);

    /* Tell the runtime the state moved so the next beat carries it. */
    DeviceRuntime::instance().notifyStateChanged();
    return AckStatus::OK;
}

/** STATE_RESPONSE for a LIGHT: [on, brightness, r, g, b, colour_temp]. */
static uint8_t lightStatus(uint8_t* out, uint8_t max) {
    if (max < 6) {
        return 0;
    }
    out[0] = light_on ? 1 : 0;
    out[1] = light_level;
    out[2] = out[3] = out[4] = 0; /* no RGB on a bare devkit LED */
    out[5]                   = 0;
    return 6;
}

static void identifyLight() {
    for (int i = 0; i < 3; i++) {
        gpio_set_level(static_cast<gpio_num_t>(LED_PIN), 1);
        vTaskDelay(pdMS_TO_TICKS(200));
        gpio_set_level(static_cast<gpio_num_t>(LED_PIN), 0);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    applyLed();
}

#endif /* SYS_TEST_LIGHT */

/* ─── Sensor ─────────────────────────────────────────────────────────────── */

#if defined(SYS_TEST_SENSOR)

static float sensor_temp = 22.5f;
static float sensor_hum  = 45.0f;

static AckStatus onSensorCommand(uint16_t src_uid, uint8_t function_code, const uint8_t* params,
                                 uint8_t len) {
    (void)src_uid;
    (void)params;
    (void)len;

    switch (static_cast<FnSensor>(function_code)) {
        case FnSensor::READ_TEMPERATURE:
        case FnSensor::READ_HUMIDITY:
            /* The reading rides on the STATE_RESPONSE the runtime sends. */
            return AckStatus::OK;
        default:
            return AckStatus::NOT_SUPPORTED;
    }
}

/** STATE_RESPONSE for a SENSOR: [temp f32][humidity f32][motion][light]. */
static uint8_t sensorStatus(uint8_t* out, uint8_t max) {
    if (max < 10) {
        return 0;
    }
    protoPutF32(out + 0, sensor_temp);
    protoPutF32(out + 4, sensor_hum);
    out[8] = 0;
    out[9] = 0;
    return 10;
}

#endif /* SYS_TEST_SENSOR */

/* ─── Controller ─────────────────────────────────────────────────────────── */

#if defined(SYS_TEST_CONTROLLER)

static AckStatus onControllerCommand(uint16_t src_uid, uint8_t function_code, const uint8_t* params,
                                     uint8_t len) {
    (void)src_uid;
    (void)function_code;
    (void)params;
    (void)len;
    return AckStatus::NOT_SUPPORTED;
}

static uint8_t controllerStatus(uint8_t* out, uint8_t max) {
    if (max < 2) {
        return 0;
    }
    out[0] = static_cast<uint8_t>(DeviceDirectory::instance().count());
    out[1] = static_cast<uint8_t>(DeviceDirectory::instance().onlineCount());
    return 2;
}

/** Report anything a paired device tells us. */
static void onPeerState(uint16_t src_uid, DeviceType type, uint8_t function_code,
                        const uint8_t* params, uint8_t len) {
    (void)function_code;

    switch (type) {
        case DeviceType::SENSOR:
            if (len >= 8) {
                ESP_LOGI(TAG, "0x%04X sensor: %.1f C  %.0f%%", src_uid, protoGetF32(params + 0),
                         protoGetF32(params + 4));
            }
            break;

        case DeviceType::LIGHT:
            if (len >= 2) {
                ESP_LOGI(TAG, "0x%04X light: %s %u%%", src_uid, params[0] ? "ON" : "OFF",
                         params[1]);
            }
            break;

        default:
            ESP_LOGI(TAG, "0x%04X %s reported %u byte(s)", src_uid, deviceTypeName(type), len);
            break;
    }
}

/**
 * Pair anything that asks.
 *
 * Fine for a bench with three boards on it and wrong for a real house, which
 * is why the shipping controller waits for a button press instead.
 */
static void onPairCandidate(const PairCandidate& candidate) {
    ESP_LOGI(TAG, "candidate: %s fw %u.%u, nonce 0x%08X", deviceTypeName(candidate.type),
             static_cast<unsigned>(candidate.fw_version >> 8),
             static_cast<unsigned>(candidate.fw_version & 0xFF),
             static_cast<unsigned>(candidate.nonce));

    const esp_err_t err = PairingManager::instance().accept(candidate.nonce);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "  paired");
    } else {
        ESP_LOGW(TAG, "  pairing failed: %s", esp_err_to_name(err));
    }
}

static void onDirectoryEvent(DirectoryEvent event, const DeviceEntry& entry) {
    switch (event) {
        case DirectoryEvent::ADDED:
            ESP_LOGI(TAG, ">>> ADDED  0x%04X %s", entry.uid, deviceTypeName(entry.type));
            break;
        case DirectoryEvent::ONLINE:
            ESP_LOGI(TAG, ">>> ONLINE 0x%04X", entry.uid);
            break;
        case DirectoryEvent::OFFLINE:
            ESP_LOGW(TAG, "<<< OFFLINE 0x%04X", entry.uid);
            break;
        default:
            break;
    }
}

#endif /* SYS_TEST_CONTROLLER */

/* ─── Main ───────────────────────────────────────────────────────────────── */

extern "C" void app_main(void) {
    DeviceRuntimeConfig cfg;
    cfg.fw_version  = FW_VERSION;
    cfg.hw_revision = HW_REVISION;

#if defined(SYS_TEST_CONTROLLER)
    ESP_LOGI(TAG, "== CONTROLLER: pairs and drives whatever it finds ==");
    cfg.type       = DeviceType::MAIN_CONTROLLER;
    cfg.on_command = onControllerCommand;
    cfg.status     = controllerStatus;
#elif defined(SYS_TEST_SENSOR)
    ESP_LOGI(TAG, "== SENSOR: reports climate ==");
    cfg.type       = DeviceType::SENSOR;
    cfg.on_command = onSensorCommand;
    cfg.status     = sensorStatus;
#else
    ESP_LOGI(TAG, "== LIGHT: ON/OFF/TOGGLE/SET_BRIGHTNESS ==");
    initLed();
    cfg.type        = DeviceType::LIGHT;
    cfg.on_command  = onLightCommand;
    cfg.status      = lightStatus;
    cfg.on_identify = identifyLight;
#endif

    /* Brings up NVS, identity, the protocol, ESP-NOW, pairing and heartbeat. */
    ESP_ERROR_CHECK(DeviceRuntime::instance().begin(cfg));

#if defined(SYS_TEST_CONTROLLER)
    /* The controller assigns its own UID; nobody else is around to. */
    DeviceIdentity& me = DeviceIdentity::instance();
    if (me.uid() != UID_MAIN_CONTROLLER) {
        me.setUid(UID_MAIN_CONTROLLER);
    }

    DeviceDirectory::instance().begin();
    DeviceDirectory::instance().setEventCallback(onDirectoryEvent);

    PairingManager& pm = PairingManager::instance();
    pm.begin();
    pm.setCandidateCallback(onPairCandidate);

    Protocol& proto = Protocol::instance();
    proto.setStateHandler(onPeerState);
    proto.setPeerLookup([](uint16_t uid, PeerRoute& out) {
        return DeviceDirectory::instance().route(uid, out);
    });
    proto.setAnnounceHandler(
            [](const AnnouncementPacket& pkt, Transport via, const uint8_t* link_addr) {
                PairingManager::instance().onAnnouncement(pkt, via, link_addr);
            });
#endif

    ESP_LOGI(TAG, "ready, uid 0x%04X", DeviceIdentity::instance().uid());

    uint32_t tick = 0;
    while (true) {
        /* Announce while unpaired, heartbeat once paired. */
        DeviceRuntime::instance().tick();
        vTaskDelay(pdMS_TO_TICKS(100));

        if (++tick % (TICK_MS / 100) != 0) {
            continue;
        }

#if defined(SYS_TEST_CONTROLLER)
        DeviceDirectory& dir = DeviceDirectory::instance();
        dir.sweepStale();
        PairingManager::instance().sweepExpired();

        ESP_LOGI(TAG, "-- %u/%u online --", dir.onlineCount(), dir.count());

        dir.forEach([](const DeviceEntry& dev) {
            if (dev.type == DeviceType::LIGHT && dev.isOnline()) {
                Protocol::instance().send(dev.uid, DeviceType::LIGHT,
                                          static_cast<uint8_t>(FnLight::TOGGLE));
            }
            return true;
        });

#elif defined(SYS_TEST_SENSOR)
        /* Drift the reading so the controller has something changing to show. */
        sensor_temp += (static_cast<float>(esp_random() % 100) - 50.0f) / 100.0f;
        if (sensor_temp < 15.0f) {
            sensor_temp = 15.0f;
        }
        if (sensor_temp > 35.0f) {
            sensor_temp = 35.0f;
        }
        DeviceRuntime::instance().notifyStateChanged();
        ESP_LOGI(TAG, "temp %.1f C", sensor_temp);

#else
        ESP_LOGI(TAG, "light %s %u%%  uid 0x%04X", light_on ? "ON" : "OFF", light_level,
                 DeviceIdentity::instance().uid());
#endif
    }
}
