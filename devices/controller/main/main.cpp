/*
 * =============================================================================
 * FILE:        main.cpp
 * PROJECT:     Main House Controller
 * AUTHOR:      AbedX69
 * VERSION:     2.0.0
 * PLATFORM:    ESP32-S3 WROOM
 * =============================================================================
 *
 * Central hub of the smart home ecosystem. Wall-mounted panel with
 * multiple displays and physical controls.
 *
 * HARDWARE:
 *   ILI9341 320×240 (LVGL) + XPT2046 touch
 *   EPaper 2.13" (house status card)
 *   5x SSD1306 128×64 via PCA9548A I2C mux
 *   2x RotaryEncoder (navigate + adjust)
 *   8x Button (scenes, all-off, mute, pair, power)
 *   4x TouchSensor TTP223 (screen shortcuts)
 *   1x Buzzer (audio feedback)
 *
 * PIN MAP (ESP32-S3 WROOM):
 *
 *   SPI (shared): MOSI=11, MISO=13, SCK=12
 *     ILI9341:  CS=10, DC=5,  RST=4,  BL=9
 *     XPT2046:  CS=6,  IRQ=7
 *     EPaper:   CS=14, DC=21, RST=47, BUSY=48
 *
 *   I2C: SDA=15, SCL=16, MUX=0x70
 *     CH0=Room1, CH1=Room2, CH2=Room3, CH3=Lights, CH4=Climate
 *
 *   ENC1: A=39 B=40 SW=38   ENC2: A=41 B=42 SW=37
 *   BTN: S1=1 S2=2 S3=3 S4=33 ALLOFF=8 MUTE=17 PAIR=18 PWR=0
 *   TOUCH: Home=35 Lights=36 Scenes=44 Settings=43
 *   BUZZER: 46
 * =============================================================================
 */

#include <cstdio>
#include <cstring>
#include <cmath>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "nvs_flash.h"

#include "lvgl.h"
#include "mqtt_client.h"

/* Hardware drivers */
#include "ili9341.h"
#include "xpt2046.h"
#include "epaper.h"
#include "ssd1306.h"
#include "pca9548a.h"
#include "encoder.h"
#include "button.h"
#include "touch.h"
#include "buzzer.h"

/* Ecosystem */
#include "automation.h"
#include "cloud_relay.h"
#include "config_store.h"
#include "device_directory.h"
#include "device_runtime.h"
#include "heartbeat.h"
#include "pairing.h"
#include "protocol.h"
#include "protocol_packet.h"
#include "room_directory.h"
#include "room_modes.h"
#include "event_logger.h"
#include "notify.h"
#include "setup_wizard.h"
#include "web_api.h"

static const char* TAG = "Controller";

/* ═══════════════════════════════════════════════════════════════════════
 * CONSTANTS
 * ═══════════════════════════════════════════════════════════════════════ */

static constexpr uint16_t FW_VERSION          = 0x0200; /**< 2.0 */
static constexpr uint8_t HW_REVISION          = 1;
static constexpr uint8_t BRIGHTNESS_MAX       = 100; /**< Full brightness (v2 wire units are %). */
static constexpr int BRIGHTNESS_STEP          = 2;   /**< Percent change per encoder detent. */
static constexpr uint32_t MAIN_LOOP_PERIOD_MS = 100; /**< Main loop poll interval. */
static constexpr uint32_t OLED_FAST_EVERY     = 10; /**< Lights/Climate OLED cadence (loops ≈1s). */
static constexpr uint32_t OLED_SLOW_EVERY     = 30; /**< Room OLED cadence (loops ≈3s). */
static constexpr uint32_t LVGL_DATA_EVERY     = 5; /**< LVGL data refresh cadence (loops ≈500ms). */
static constexpr uint32_t LVGL_TICK_MS        = 5; /**< lv_tick_inc period. */
static constexpr uint32_t LVGL_HANDLER_MS     = 10;      /**< lv_timer_handler task delay. */
static constexpr uint32_t LVGL_MUTEX_WAIT_MS  = 50;      /**< Handler-task mutex wait. */
static constexpr uint32_t LVGL_UI_MUTEX_WAIT_MS = 20;    /**< Main-loop mutex wait. */
static constexpr float HOT_TEMP_C               = 35.0f; /**< E-paper "HIGH TEMP!" threshold. */
static constexpr uint32_t MQTT_DEFAULT_PORT     = 1883;  /**< Default MQTT broker port. */

/* ═══════════════════════════════════════════════════════════════════════
 * PIN DEFINITIONS
 * ═══════════════════════════════════════════════════════════════════════ */

#define PIN_SPI_MOSI GPIO_NUM_11
#define PIN_SPI_MISO GPIO_NUM_13
#define PIN_SPI_SCK  GPIO_NUM_12

#define PIN_LCD_CS  GPIO_NUM_10
#define PIN_LCD_DC  GPIO_NUM_5
#define PIN_LCD_RST GPIO_NUM_4
#define PIN_LCD_BL  GPIO_NUM_9

#define PIN_TOUCH_CS  GPIO_NUM_6
#define PIN_TOUCH_IRQ GPIO_NUM_7

#define PIN_EP_CS   GPIO_NUM_14
#define PIN_EP_DC   GPIO_NUM_21
#define PIN_EP_RST  GPIO_NUM_47
#define PIN_EP_BUSY GPIO_NUM_48

#define PIN_I2C_SDA GPIO_NUM_15
#define PIN_I2C_SCL GPIO_NUM_16

#define PIN_ENC1_CLK GPIO_NUM_39
#define PIN_ENC1_DT  GPIO_NUM_40
#define PIN_ENC1_SW  GPIO_NUM_38
#define PIN_ENC2_CLK GPIO_NUM_41
#define PIN_ENC2_DT  GPIO_NUM_42
#define PIN_ENC2_SW  GPIO_NUM_37

#define PIN_BTN_S1     GPIO_NUM_1
#define PIN_BTN_S2     GPIO_NUM_2
#define PIN_BTN_S3     GPIO_NUM_3
#define PIN_BTN_S4     GPIO_NUM_33
#define PIN_BTN_ALLOFF GPIO_NUM_8
#define PIN_BTN_MUTE   GPIO_NUM_17
#define PIN_BTN_PAIR   GPIO_NUM_18
#define PIN_BTN_POWER  GPIO_NUM_0

#define PIN_TCH_HOME     GPIO_NUM_35
#define PIN_TCH_LIGHTS   GPIO_NUM_36
#define PIN_TCH_SCENES   GPIO_NUM_44
#define PIN_TCH_SETTINGS GPIO_NUM_43

#define PIN_BUZZER GPIO_NUM_46

/* ═══════════════════════════════════════════════════════════════════════
 * HARDWARE OBJECTS
 * ═══════════════════════════════════════════════════════════════════════ */

static ILI9341 lcd(PIN_SPI_MOSI, PIN_SPI_MISO, PIN_SPI_SCK, PIN_LCD_CS, PIN_LCD_DC, PIN_LCD_RST,
                   PIN_LCD_BL);

static XPT2046 xpt(SPI2_HOST, PIN_TOUCH_CS, PIN_TOUCH_IRQ);

static EPaper epaper(PIN_SPI_MOSI, PIN_SPI_SCK, PIN_EP_CS, PIN_EP_DC, PIN_EP_RST, PIN_EP_BUSY);

static PCA9548A mux(PIN_I2C_SDA, PIN_I2C_SCL);

static SSD1306 oled(PIN_I2C_SDA, PIN_I2C_SCL);

static RotaryEncoder enc_nav(PIN_ENC1_CLK, PIN_ENC1_DT, PIN_ENC1_SW);
static RotaryEncoder enc_adj(PIN_ENC2_CLK, PIN_ENC2_DT, PIN_ENC2_SW);

static Button btn_s1(PIN_BTN_S1);
static Button btn_s2(PIN_BTN_S2);
static Button btn_s3(PIN_BTN_S3);
static Button btn_s4(PIN_BTN_S4);
static Button btn_alloff(PIN_BTN_ALLOFF);
static Button btn_mute(PIN_BTN_MUTE);
static Button btn_pair(PIN_BTN_PAIR);
static Button btn_power(PIN_BTN_POWER);

static TouchSensor tch_home(PIN_TCH_HOME);
static TouchSensor tch_lights(PIN_TCH_LIGHTS);
static TouchSensor tch_scenes(PIN_TCH_SCENES);
static TouchSensor tch_settings(PIN_TCH_SETTINGS);

static Buzzer buzzer(PIN_BUZZER);

/* ═══════════════════════════════════════════════════════════════════════
 * STATE
 * ═══════════════════════════════════════════════════════════════════════ */

bool cached_light_on       = false;
uint8_t cached_light_level = 0;
float cached_temp          = 0.0f;
float cached_humidity      = 0.0f;
bool cached_garage_open    = false;
bool audio_muted           = false;

static int64_t last_epaper_us               = 0;
static constexpr int64_t EPAPER_INTERVAL_US = 300000000LL; /**< 5 min between e-paper refreshes. */

/* ═══════════════════════════════════════════════════════════════════════
 * MQTT BRIDGE — Home Assistant Integration
 * ═══════════════════════════════════════════════════════════════════════
 *
 * Bridges the ESP-NOW ecosystem to Home Assistant via MQTT.
 *
 * How it works:
 *   1. Connects to user's Mosquitto broker (HA add-on or standalone)
 *   2. Publishes HA auto-discovery configs so devices appear automatically
 *   3. Publishes state updates when ESP-NOW reports come in
 *   4. Subscribes to command topics, translates HA commands to ESP-NOW
 *
 * Everything is addressed by UID, driven off DeviceDirectory. An earlier
 * version hardcoded one light, one socket and one garage on fixed topics, so
 * a second light of any kind was invisible to Home Assistant and a command
 * meant for it went to whichever one answered first.
 *
 * Topics:
 *   homeassistant/<component>/smartyy_<uid>/config   discovery (retained)
 *   smartyy/<uid>/state                              JSON state (retained)
 *   smartyy/<uid>/available                          online | offline
 *   smartyy/<uid>/set                                commands from HA
 *
 * Device type → HA component:
 *   LIGHT                 → light   (JSON schema, brightness 0-100)
 *   SWITCH, OUTLET        → switch
 *   FAN                   → fan
 *   LOCK                  → lock
 *   GARAGE_DOOR, BLINDS   → cover
 *   SENSOR                → sensor  (one entity per metric)
 * Types with no sensible MQTT mapping are simply not published.
 *
 * MQTT broker config is stored in NVS via ConfigStore:
 *   mqtt_host  = "192.168.1.100" (default: homeassistant.local)
 *   mqtt_port  = 1883
 *   mqtt_user  = "" (optional)
 *   mqtt_pass  = "" (optional)
 * ═══════════════════════════════════════════════════════════════════════ */

static esp_mqtt_client_handle_t mqtt_client = nullptr;
static bool mqtt_connected                  = false;
static bool mqtt_discovery_sent             = false;

/**
 * @brief Publish a string to an MQTT topic (QoS 1).
 *
 * @param topic   Topic to publish to.
 * @param payload Null-terminated payload string.
 * @param retain  Set the MQTT retain flag.
 * @return Message ID, or -1 if not connected.
 */
static int mqttPub(const char* topic, const char* payload, bool retain = false) {
    if (!mqtt_connected || !mqtt_client)
        return -1;
    return esp_mqtt_client_publish(mqtt_client, topic, payload, 0, 1, retain ? 1 : 0);
}

/* ── HA Auto-Discovery ─────────────────────────────────────────────── */

/**
 * @brief Home Assistant component name for a device type, or nullptr.
 *
 * Returning nullptr is not a failure — a camera or a speaker has no MQTT
 * component that would mean anything, so those are simply not published.
 */
static const char* mqttComponentFor(DeviceType type) {
    switch (type) {
        case DeviceType::LIGHT:
            return "light";
        case DeviceType::SWITCH:
            return "switch";
        case DeviceType::OUTLET:
            return "switch";
        case DeviceType::FAN:
            return "fan";
        case DeviceType::LOCK:
            return "lock";
        case DeviceType::GARAGE_DOOR:
            return "cover";
        case DeviceType::BLINDS:
            return "cover";
        case DeviceType::SENSOR:
            return "sensor";
        default:
            return nullptr;
    }
}

/** @brief The `device` block HA uses to group entities under one card. */
static int mqttDeviceBlock(char* out, size_t max, const DeviceEntry& dev) {
    return snprintf(out, max,
                    "\"device\":{\"identifiers\":[\"smartyy_%04X\"],\"name\":\"%s\","
                    "\"manufacturer\":\"Smartyy\",\"model\":\"%s\","
                    "\"sw_version\":\"%u.%u\"}",
                    dev.uid, dev.name[0] != '\0' ? dev.name : deviceTypeName(dev.type),
                    deviceTypeName(dev.type), static_cast<unsigned>(dev.fw_version >> 8),
                    static_cast<unsigned>(dev.fw_version & 0xFF));
}

/**
 * @brief Publish the HA discovery config for one device.
 *
 * Every entity is addressed by UID. The old bridge hardcoded one light, one
 * socket and one garage on fixed topics, so a second light was invisible and
 * a command meant for it went to the first one.
 */
static void mqttPublishDiscoveryFor(const DeviceEntry& dev) {
    const char* component = mqttComponentFor(dev.type);
    if (component == nullptr) {
        return;
    }

    char device_block[192];
    mqttDeviceBlock(device_block, sizeof(device_block), dev);

    const char* label = dev.name[0] != '\0' ? dev.name : deviceTypeName(dev.type);
    char topic[160];
    char payload[640];

    /* A sensor is several entities, so it does not fit the one-config shape. */
    if (dev.type == DeviceType::SENSOR) {
        struct {
            const char* key;
            const char* suffix;
            const char* device_class;
            const char* unit;
        } metrics[] = {
                {"temperature", "temp", "temperature", "°C"},
                {"humidity", "hum", "humidity", "%"},
        };
        for (auto& m : metrics) {
            snprintf(topic, sizeof(topic), "homeassistant/sensor/smartyy_%04X_%s/config", dev.uid,
                     m.suffix);
            snprintf(payload, sizeof(payload),
                     "{\"name\":\"%s %s\",\"unique_id\":\"smartyy_%04X_%s\","
                     "\"state_topic\":\"smartyy/%04X/state\","
                     "\"value_template\":\"{{ value_json.%s }}\","
                     "\"device_class\":\"%s\",\"unit_of_measurement\":\"%s\","
                     "\"availability_topic\":\"smartyy/%04X/available\",%s}",
                     label, m.key, dev.uid, m.suffix, dev.uid, m.key, m.device_class, m.unit,
                     dev.uid, device_block);
            mqttPub(topic, payload, true);
        }
        return;
    }

    snprintf(topic, sizeof(topic), "homeassistant/%s/smartyy_%04X/config", component, dev.uid);

    switch (dev.type) {
        case DeviceType::LIGHT:
            /*
             * brightness_scale is 100, not 255. v2 carries brightness as a
             * percentage; the old config advertised 255, so HA sent 0-255 and
             * the bridge clamped anything above 100 — the slider did nothing
             * past 39%.
             */
            snprintf(payload, sizeof(payload),
                     "{\"name\":null,\"unique_id\":\"smartyy_%04X\","
                     "\"command_topic\":\"smartyy/%04X/set\","
                     "\"state_topic\":\"smartyy/%04X/state\","
                     "\"schema\":\"json\",\"brightness\":true,\"brightness_scale\":100,"
                     "\"availability_topic\":\"smartyy/%04X/available\",%s}",
                     dev.uid, dev.uid, dev.uid, dev.uid, device_block);
            break;

        case DeviceType::SWITCH:
        case DeviceType::OUTLET:
        case DeviceType::FAN:
            snprintf(payload, sizeof(payload),
                     "{\"name\":null,\"unique_id\":\"smartyy_%04X\","
                     "\"command_topic\":\"smartyy/%04X/set\","
                     "\"state_topic\":\"smartyy/%04X/state\","
                     "\"value_template\":\"{{ value_json.state }}\","
                     "\"payload_on\":\"ON\",\"payload_off\":\"OFF\","
                     "\"availability_topic\":\"smartyy/%04X/available\",%s}",
                     dev.uid, dev.uid, dev.uid, dev.uid, device_block);
            break;

        case DeviceType::LOCK:
            snprintf(payload, sizeof(payload),
                     "{\"name\":null,\"unique_id\":\"smartyy_%04X\","
                     "\"command_topic\":\"smartyy/%04X/set\","
                     "\"state_topic\":\"smartyy/%04X/state\","
                     "\"value_template\":\"{{ value_json.state }}\","
                     "\"payload_lock\":\"LOCK\",\"payload_unlock\":\"UNLOCK\","
                     "\"state_locked\":\"LOCKED\",\"state_unlocked\":\"UNLOCKED\","
                     "\"availability_topic\":\"smartyy/%04X/available\",%s}",
                     dev.uid, dev.uid, dev.uid, dev.uid, device_block);
            break;

        case DeviceType::GARAGE_DOOR:
        case DeviceType::BLINDS:
            snprintf(payload, sizeof(payload),
                     "{\"name\":null,\"unique_id\":\"smartyy_%04X\","
                     "\"command_topic\":\"smartyy/%04X/set\","
                     "\"state_topic\":\"smartyy/%04X/state\","
                     "\"value_template\":\"{{ value_json.state }}\","
                     "\"position_topic\":\"smartyy/%04X/state\","
                     "\"position_template\":\"{{ value_json.position }}\","
                     "\"payload_open\":\"OPEN\",\"payload_close\":\"CLOSE\","
                     "\"payload_stop\":\"STOP\","
                     "\"state_open\":\"open\",\"state_closed\":\"closed\","
                     "\"device_class\":\"%s\","
                     "\"availability_topic\":\"smartyy/%04X/available\",%s}",
                     dev.uid, dev.uid, dev.uid, dev.uid,
                     dev.type == DeviceType::GARAGE_DOOR ? "garage" : "shade", dev.uid,
                     device_block);
            break;

        default:
            return;
    }

    mqttPub(topic, payload, true);

    char avail[48];
    snprintf(avail, sizeof(avail), "smartyy/%04X/available", dev.uid);
    mqttPub(avail, dev.isOnline() ? "online" : "offline", true);
}

/**
 * @brief Publish discovery for every paired device.
 *
 * Called once after MQTT connects, and again whenever a device is paired.
 */
static void mqttPublishDiscovery() {
    uint16_t published = 0;
    DeviceDirectory::instance().forEach([&](const DeviceEntry& dev) {
        mqttPublishDiscoveryFor(dev);
        if (mqttComponentFor(dev.type) != nullptr) {
            published++;
        }
        return true;
    });
    ESP_LOGI(TAG, "MQTT discovery published for %u device(s)", published);
}

/** @brief Tell HA a device has been unpaired, by clearing its retained config. */
static void mqttRetractDiscovery(const DeviceEntry& dev) {
    const char* component = mqttComponentFor(dev.type);
    if (component == nullptr) {
        return;
    }
    char topic[160];
    if (dev.type == DeviceType::SENSOR) {
        for (const char* suffix : {"temp", "hum"}) {
            snprintf(topic, sizeof(topic), "homeassistant/sensor/smartyy_%04X_%s/config", dev.uid,
                     suffix);
            mqttPub(topic, "", true); /* empty retained payload = entity removed */
        }
        return;
    }
    snprintf(topic, sizeof(topic), "homeassistant/%s/smartyy_%04X/config", component, dev.uid);
    mqttPub(topic, "", true);
}

/* ── State Publishing (called when ESP-NOW state reports arrive) ──── */

/**
 * @brief Publish one device's state as JSON on its own topic.
 *
 * One retained JSON document per device rather than a topic per field: HA
 * reads it with value_template, and a device that has not reported since the
 * broker restarted still shows its last known state.
 */
static void mqttPublishDeviceState(const DeviceEntry& dev, const uint8_t* params, uint8_t len) {
    if (mqttComponentFor(dev.type) == nullptr) {
        return;
    }

    char topic[48];
    char payload[192];
    snprintf(topic, sizeof(topic), "smartyy/%04X/state", dev.uid);

    switch (dev.type) {
        case DeviceType::LIGHT:
            /* [on][brightness][r][g][b][colour_temp] */
            if (len < 2) {
                return;
            }
            snprintf(payload, sizeof(payload), "{\"state\":\"%s\",\"brightness\":%u}",
                     params[0] ? "ON" : "OFF", params[1]);
            break;

        case DeviceType::SWITCH:
        case DeviceType::OUTLET:
        case DeviceType::FAN:
            if (len < 1) {
                return;
            }
            snprintf(payload, sizeof(payload), "{\"state\":\"%s\"}", params[0] ? "ON" : "OFF");
            break;

        case DeviceType::LOCK:
            /* [is_locked][battery_percent] */
            if (len < 1) {
                return;
            }
            snprintf(payload, sizeof(payload), "{\"state\":\"%s\"}",
                     params[0] ? "LOCKED" : "UNLOCKED");
            break;

        case DeviceType::GARAGE_DOOR:
        case DeviceType::BLINDS:
            /* [position 0-100][is_moving] */
            if (len < 1) {
                return;
            }
            snprintf(payload, sizeof(payload), "{\"state\":\"%s\",\"position\":%u}",
                     params[0] > 0 ? "open" : "closed", params[0]);
            break;

        case DeviceType::SENSOR:
            /* [temp f32][humidity f32][motion][light] */
            if (len < 8) {
                return;
            }
            snprintf(payload, sizeof(payload),
                     "{\"temperature\":%.1f,\"humidity\":%.1f,\"motion\":%s}",
                     protoGetF32(params + 0), protoGetF32(params + 4),
                     (len >= 9 && params[8]) ? "true" : "false");
            break;

        default:
            return;
    }

    mqttPub(topic, payload, true);
}

/** @brief Publish a device's availability, so HA greys it out when offline. */
static void mqttPublishAvailability(const DeviceEntry& dev) {
    if (mqttComponentFor(dev.type) == nullptr) {
        return;
    }
    char topic[48];
    snprintf(topic, sizeof(topic), "smartyy/%04X/available", dev.uid);
    mqttPub(topic, dev.isOnline() ? "online" : "offline", true);
}

/* ═══════════════════════════════════════════════════════════════════════
 * HOUSE CONTROL HELPERS
 *
 * Shared by the MQTT bridge, the LVGL UI, the physical buttons and the
 * REST API - every one of them ultimately means "command a device".
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief First online device of a given type, anywhere in the house.
 *
 * v1 had DeviceRegistry::findByRole(). v2 has no role - a device declares its
 * DeviceType, which is also what the protocol addresses it as. This keeps the
 * "just talk to the light" convenience the UI and MQTT bridge relied on.
 *
 * @return Its UID, or UID_BROADCAST if there is no such device online.
 */
static uint16_t findOnlineOfType(DeviceType type) {
    uint16_t found = UID_BROADCAST;
    DeviceDirectory::instance().forEach([&](const DeviceEntry& d) {
        if (d.type == type && d.isOnline()) {
            found = d.uid;
            return false;
        }
        return true;
    });
    return found;
}

/** @brief Send one command and record it as a user-initiated change. */
static bool commandDevice(uint16_t uid, DeviceType type, uint8_t fn,
                          const uint8_t* params = nullptr, uint8_t len = 0) {
    if (!uidIsAssignable(uid)) {
        return false;
    }
    if (Protocol::instance().send(uid, type, fn, params, len) != ESP_OK) {
        return false;
    }
    /* Anything a person did is a deliberate departure from the active mode,
     * so the room shows as drifted and can be snapped back. */
    ModeEngine::instance().noteUserCommand(uid, fn, params, len);
    return true;
}

/** @brief Human-readable name of the mode a room is currently in. */
static const char* currentModeName(const RoomEntry& room) {
    if (room.current_mode == MODE_NONE) {
        return "no mode";
    }
    static RoomMode scratch; /* only ever read on the LVGL update path */
    if (ModeEngine::instance().loadMode(room.uid, room.current_mode, scratch) &&
        scratch.name[0] != '\0') {
        return scratch.name;
    }
    return "unnamed";
}

/** @brief Apply one mode to every room that defines it. */
static void applyModeEverywhere(uint16_t mode_id, const char* label) {
    uint16_t rooms   = 0;
    uint16_t devices = 0;

    RoomDirectory::instance().forEach([&](const RoomEntry& room) {
        if (!ModeEngine::instance().hasMode(room.uid, mode_id)) {
            return true; /* a garage has no "Sleep" - leave it alone */
        }
        uint8_t commanded = 0;
        if (ModeEngine::instance().applyMode(room.uid, mode_id, &commanded) == ESP_OK) {
            rooms++;
            devices = static_cast<uint16_t>(devices + commanded);
        }
        return true;
    });

    ESP_LOGI(TAG, "mode \"%s\": %u room(s), %u device(s)", label, rooms, devices);
    EventLogger::instance().info(EventCat::COMMAND, nullptr, label);
}

/**
 * @brief Turn off every controllable device in the house.
 *
 * v1 broadcast a single OFF to everyone. That reached locks too, and a button
 * on a wall panel that can unlock the front door is a defect, not a feature.
 * This walks the directory and skips anything where "off" is not safe.
 */
static void allOff() {
    uint16_t sent = 0;

    DeviceDirectory::instance().forEach([&](const DeviceEntry& dev) {
        if (!dev.isOnline() || !modeTypeIsControllable(dev.type)) {
            return true;
        }
        if (dev.type == DeviceType::LOCK || dev.type == DeviceType::GARAGE_DOOR) {
            return true; /* never actuated by a blanket command */
        }

        /*
         * There is no universal "off" function code, so each type is mapped
         * explicitly. Anything without an unambiguous off - a thermostat, a
         * blind - is left alone rather than guessed at.
         */
        uint8_t fn = 0;
        switch (dev.type) {
            case DeviceType::LIGHT:
                fn = static_cast<uint8_t>(FnLight::OFF);
                break;
            case DeviceType::OUTLET:
                fn = static_cast<uint8_t>(FnOutlet::OFF);
                break;
            case DeviceType::SWITCH:
                fn = static_cast<uint8_t>(FnSwitch::OFF);
                break;
            case DeviceType::FAN:
                fn = static_cast<uint8_t>(FnFan::OFF);
                break;
            default:
                return true;
        }
        if (commandDevice(dev.uid, dev.type, fn)) {
            sent++;
        }
        return true;
    });

    ESP_LOGW(TAG, "all off: %u device(s); locks and doors untouched", sent);
    EventLogger::instance().warn(EventCat::COMMAND, nullptr, "All OFF triggered");
}

/**
 * @brief Accept whichever devices are currently announcing themselves.
 *
 * PairingManager collects candidates from announcements continuously. The
 * button is the user's confirmation, which is the part that has to be a
 * deliberate physical act - anything else pairs the neighbour's light.
 */
static void openPairingWindow() {
    PairingManager& pm = PairingManager::instance();
    if (pm.pending() == 0) {
        /*
         * Empty queue has two very different causes and they must not feel the
         * same. A device provisioned with the wrong install code is dropped
         * before it ever becomes a candidate, so from here it looks exactly
         * like a device that is unplugged — and the user goes off to
         * power-cycle a light that is working perfectly.
         */
        if (pm.rejectedProofRecently()) {
            ESP_LOGW(TAG, "a device was heard but refused: install code does not match");
            Notify::instance().error("Wrong install code");
            EventLogger::instance().warn(EventCat::PAIRING, nullptr,
                                         "Device refused: install code mismatch");
        } else {
            ESP_LOGI(TAG, "no devices waiting to pair");
            Notify::instance().info("No devices found");
        }
        buzzer.error();
        return;
    }

    uint32_t nonces[MAX_PAIRING_CANDIDATES];
    uint8_t n = 0;
    pm.forEach([&](const PairCandidate& c) {
        if (n < MAX_PAIRING_CANDIDATES) {
            nonces[n++] = c.nonce;
        }
        return true;
    });

    /* accept() mutates the candidate list, so the nonces are collected first. */
    uint8_t paired = 0;
    for (uint8_t i = 0; i < n; i++) {
        if (pm.accept(nonces[i]) == ESP_OK) {
            paired++;
        }
    }

    ESP_LOGI(TAG, "paired %u of %u waiting device(s)", paired, n);
    EventLogger::instance().info(EventCat::PAIRING, nullptr,
                                 paired > 0 ? "Devices paired" : "Pairing failed");

    char msg[NOTIFY_MSG_LEN];
    if (paired > 0) {
        snprintf(msg, sizeof(msg), "Paired %u device%s", paired, paired == 1 ? "" : "s");
        Notify::instance().success(msg);
        buzzer.success();
    } else {
        Notify::instance().error("Pairing failed");
        buzzer.error();
    }
}

/* ── Command Handling (HA → ESP-NOW) ──────────────────────────────── */

/** @brief Pull the UID out of `smartyy/<uid>/set`, or UID_BROADCAST. */
static uint16_t mqttUidFromTopic(const char* topic, int topic_len) {
    static const char PREFIX[] = "smartyy/";
    const int prefix_len       = sizeof(PREFIX) - 1;

    if (topic_len < prefix_len + 4 || strncmp(topic, PREFIX, prefix_len) != 0) {
        return UID_BROADCAST;
    }

    uint16_t uid = 0;
    for (int i = 0; i < 4; i++) {
        const char c = topic[prefix_len + i];
        uint8_t nib;
        if (c >= '0' && c <= '9')
            nib = static_cast<uint8_t>(c - '0');
        else if (c >= 'A' && c <= 'F')
            nib = static_cast<uint8_t>(c - 'A' + 10);
        else if (c >= 'a' && c <= 'f')
            nib = static_cast<uint8_t>(c - 'a' + 10);
        else
            return UID_BROADCAST;
        uid = static_cast<uint16_t>((uid << 4) | nib);
    }
    return uid;
}

/** @brief Read an integer field out of a flat JSON object, or `fallback`. */
static int mqttJsonInt(const char* json, const char* key, int fallback) {
    char needle[32];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char* at = strstr(json, needle);
    if (at == nullptr) {
        return fallback;
    }
    at = strchr(at, ':');
    if (at == nullptr) {
        return fallback;
    }
    return atoi(at + 1);
}

/** @brief True if a flat JSON object carries `"key":"value"`. */
static bool mqttJsonStrIs(const char* json, const char* key, const char* value) {
    char needle[48];
    snprintf(needle, sizeof(needle), "\"%s\":\"%s\"", key, value);
    return strstr(json, needle) != nullptr;
}

/**
 * @brief Translate an incoming HA MQTT command to a v2 protocol command.
 *
 * Topics are `smartyy/<uid>/set`, so the device is named by the topic rather
 * than guessed from its type. The old bridge matched fixed strings like
 * "smarthome/light/set" and then sent to whichever light answered first —
 * with two lights, one of them could not be controlled at all.
 */
static void mqttHandleCommand(const char* topic, int topic_len, const char* data, int data_len) {
    char val[96]  = {};
    const int len = data_len < static_cast<int>(sizeof(val)) - 1
                            ? data_len
                            : static_cast<int>(sizeof(val)) - 1;
    memcpy(val, data, len);
    val[len] = '\0';

    const uint16_t uid = mqttUidFromTopic(topic, topic_len);
    if (!uidIsAssignable(uid)) {
        ESP_LOGW(TAG, "MQTT command on an unrecognised topic");
        return;
    }

    const DeviceEntry* dev = DeviceDirectory::instance().find(uid);
    if (dev == nullptr) {
        ESP_LOGW(TAG, "MQTT command for unknown device 0x%04X", uid);
        return;
    }

    ESP_LOGI(TAG, "MQTT cmd 0x%04X (%s): %s", uid, deviceTypeName(dev->type), val);

    const bool on = strcmp(val, "ON") == 0 || mqttJsonStrIs(val, "state", "ON");

    switch (dev->type) {
        case DeviceType::LIGHT: {
            /* JSON schema: {"state":"ON","brightness":42}. Brightness first so
             * a single message that turns on *and* dims does not flash full. */
            const int brightness = mqttJsonInt(val, "brightness", -1);
            if (on && brightness >= 0) {
                uint8_t pct = static_cast<uint8_t>(brightness > 100 ? 100 : brightness);
                commandDevice(uid, dev->type, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS), &pct,
                              1);
                return;
            }
            commandDevice(uid, dev->type, static_cast<uint8_t>(on ? FnLight::ON : FnLight::OFF));
            return;
        }

        case DeviceType::SWITCH:
            commandDevice(uid, dev->type, static_cast<uint8_t>(on ? FnSwitch::ON : FnSwitch::OFF));
            return;

        case DeviceType::OUTLET:
            commandDevice(uid, dev->type, static_cast<uint8_t>(on ? FnOutlet::ON : FnOutlet::OFF));
            return;

        case DeviceType::FAN:
            commandDevice(uid, dev->type, static_cast<uint8_t>(on ? FnFan::ON : FnFan::OFF));
            return;

        case DeviceType::LOCK:
            /* Deliberately explicit: no "anything that is not LOCK unlocks". */
            if (strcmp(val, "LOCK") == 0) {
                commandDevice(uid, dev->type, static_cast<uint8_t>(FnLock::LOCK));
            } else if (strcmp(val, "UNLOCK") == 0) {
                commandDevice(uid, dev->type, static_cast<uint8_t>(FnLock::UNLOCK));
            }
            return;

        case DeviceType::GARAGE_DOOR: {
            uint8_t fn = 0;
            if (strcmp(val, "OPEN") == 0)
                fn = static_cast<uint8_t>(FnGarage::OPEN);
            else if (strcmp(val, "CLOSE") == 0)
                fn = static_cast<uint8_t>(FnGarage::CLOSE);
            else if (strcmp(val, "STOP") == 0)
                fn = static_cast<uint8_t>(FnGarage::STOP);
            if (fn != 0) {
                commandDevice(uid, dev->type, fn);
            }
            return;
        }

        case DeviceType::BLINDS: {
            uint8_t fn = 0;
            if (strcmp(val, "OPEN") == 0)
                fn = static_cast<uint8_t>(FnBlinds::OPEN);
            else if (strcmp(val, "CLOSE") == 0)
                fn = static_cast<uint8_t>(FnBlinds::CLOSE);
            else if (strcmp(val, "STOP") == 0)
                fn = static_cast<uint8_t>(FnBlinds::STOP);
            if (fn != 0) {
                commandDevice(uid, dev->type, fn);
            }
            return;
        }

        default:
            ESP_LOGD(TAG, "no MQTT command mapping for %s", deviceTypeName(dev->type));
            return;
    }
}

/* ── MQTT Event Handler ───────────────────────────────────────────── */

/**
 * @brief MQTT client event handler (connect/disconnect/data/error).
 */
static void mqtt_event_handler(void* arg, esp_event_base_t base, int32_t event_id,
                               void* event_data) {
    esp_mqtt_event_handle_t ev = (esp_mqtt_event_handle_t)event_data;

    switch (ev->event_id) {
        case MQTT_EVENT_CONNECTED:
            ESP_LOGI(TAG, "MQTT connected to broker");
            mqtt_connected = true;

            /* Subscribe to command topics */
            /*
             * One wildcard beats a subscribe per device: it covers everything
             * paired later without reconnecting, and it cannot drift out of
             * sync with the directory.
             */
            esp_mqtt_client_subscribe(mqtt_client, "smartyy/+/set", 1);

            /* Republish everything: the broker may have restarted, and
             * retained configs are how HA learns the fleet exists. */
            mqttPublishDiscovery();
            DeviceDirectory::instance().forEach([](const DeviceEntry& dev) {
                mqttPublishAvailability(dev);
                return true;
            });
            break;

        case MQTT_EVENT_DISCONNECTED:
            ESP_LOGW(TAG, "MQTT disconnected — will auto-reconnect");
            mqtt_connected      = false;
            mqtt_discovery_sent = false;
            break;

        case MQTT_EVENT_DATA:
            mqttHandleCommand(ev->topic, ev->topic_len, ev->data, ev->data_len);
            break;

        case MQTT_EVENT_ERROR:
            ESP_LOGE(TAG, "MQTT error");
            break;

        default:
            break;
    }
}

/**
 * @brief Initialize the MQTT client from NVS broker config.
 *
 * @note Must be called after Wi-Fi is connected.
 */
static void initMQTT() {
    ConfigStore& cfg = ConfigStore::instance();

    char host[64];
    cfg.getString("mqtt_host", host, sizeof(host), "homeassistant.local");
    uint32_t port = cfg.getU32("mqtt_port", MQTT_DEFAULT_PORT);
    char user[32], pass[32];
    cfg.getString("mqtt_user", user, sizeof(user), "");
    cfg.getString("mqtt_pass", pass, sizeof(pass), "");

    char uri[96];
    snprintf(uri, sizeof(uri), "mqtt://%s:%lu", host, (unsigned long)port);

    esp_mqtt_client_config_t mqtt_cfg = {};
    mqtt_cfg.broker.address.uri       = uri;
    if (strlen(user) > 0) {
        mqtt_cfg.credentials.username                = user;
        mqtt_cfg.credentials.authentication.password = pass;
    }

    mqtt_client = esp_mqtt_client_init(&mqtt_cfg);
    esp_mqtt_client_register_event(mqtt_client, (esp_mqtt_event_id_t)ESP_EVENT_ANY_ID,
                                   mqtt_event_handler, nullptr);
    esp_mqtt_client_start(mqtt_client);

    ESP_LOGI(TAG, "MQTT client started → %s", uri);
}

/* ═══════════════════════════════════════════════════════════════════════
 * LVGL GLOBALS
 * ═══════════════════════════════════════════════════════════════════════ */

static lv_display_t* lv_disp        = nullptr;
static lv_indev_t* lv_touch_dev     = nullptr;
static SemaphoreHandle_t lvgl_mutex = nullptr;

#define DRAW_BUF_SIZE (320 * 40 * sizeof(lv_color_t))
static uint8_t* draw_buf1 = nullptr;
static uint8_t* draw_buf2 = nullptr;

/* UI element references */
static lv_obj_t* tab_view       = nullptr;
static lv_obj_t* lbl_status     = nullptr;
static lv_obj_t* lbl_home_info  = nullptr;
static lv_obj_t* lbl_home_temp  = nullptr;
static lv_obj_t* sw_light       = nullptr;
static lv_obj_t* slider_bright  = nullptr;
static lv_obj_t* lbl_bright_val = nullptr;
static lv_obj_t* device_list    = nullptr;
static lv_obj_t* scene_list     = nullptr;
static lv_obj_t* lbl_ip_addr    = nullptr;
static lv_obj_t* lbl_uptime     = nullptr;

/* OLED init flags */
enum OledCh : uint8_t { CH_ROOM1 = 0, CH_ROOM2 = 1, CH_ROOM3 = 2, CH_LIGHTS = 3, CH_CLIMATE = 4 };
static bool oled_ready[5] = {};

/* ═══════════════════════════════════════════════════════════════════════
 * LVGL CALLBACKS — route to hardware drivers
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief LVGL display flush callback — sends pixel data to ILI9341 via SPI.
 *
 * @note For full integration, ILI9341 needs a writePixels(area, data)
 * method exposed. For now this calls the existing SPI path.
 */
static void lvgl_flush_cb(lv_display_t* disp, const lv_area_t* area, uint8_t* px) {
    /* lcd.writePixels(area->x1, area->y1, area->x2, area->y2, (uint16_t*)px); */
    /* TODO: expose writePixels in ILI9341 driver for LVGL bulk transfer */
    lv_display_flush_ready(disp);
}

/**
 * @brief LVGL touch read callback — reads XPT2046 calibrated position.
 */
static void lvgl_touch_cb(lv_indev_t* indev, lv_indev_data_t* data) {
    int16_t x, y;
    if (xpt.getPosition(&x, &y)) {
        data->state   = LV_INDEV_STATE_PRESSED;
        data->point.x = x;
        data->point.y = y;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

/* ═══════════════════════════════════════════════════════════════════════
 * OLED HELPERS
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Route the shared SSD1306 driver to a mux channel (lazy init).
 */
static void oledSelect(OledCh ch) {
    mux.selectChannel(ch);
    if (!oled_ready[ch]) {
        oled.init();
        oled_ready[ch] = true;
    }
}

/**
 * @brief Render a per-room status OLED (name, online count, temp).
 */
static void updateOLED_Room(OledCh ch, const char* name, uint8_t total, uint8_t online,
                            float temp) {
    oledSelect(ch);
    oled.clear();
    oled.drawString(0, 0, name, true);

    char buf[28];
    snprintf(buf, sizeof(buf), "%d/%d online", online, total);
    oled.drawString(0, 12, buf, true);

    if (temp != 0.0f) {
        snprintf(buf, sizeof(buf), "%.1f C", temp);
        oled.drawString(0, 30, buf, true);
    }

    oled.drawRect(96, 0, 32, 12, true);
    int w = total > 0 ? (online * 28 / total) : 0;
    oled.fillRect(98, 2, w, 8, true);
    oled.update();
}

/**
 * @brief Paint the three room OLEDs from the room directory.
 *
 * These used to be hardcoded to "Living Room", "Bedroom", "Kitchen" with
 * invented device counts, so the panel showed the same three rooms whatever
 * the house actually contained. There are three physical screens, so the
 * first three rooms get one each and the rest are reachable from the LCD.
 */
static void updateOLED_Rooms() {
    const OledCh channels[]   = {CH_ROOM1, CH_ROOM2, CH_ROOM3};
    constexpr uint8_t SCREENS = sizeof(channels) / sizeof(channels[0]);

    uint8_t shown = 0;
    RoomDirectory::instance().forEach([&](const RoomEntry& room) {
        if (shown >= SCREENS) {
            return false;
        }

        uint8_t total  = 0;
        uint8_t online = 0;
        float temp     = 0.0f;
        RoomDirectory::instance().forEachDevice(room.uid, [&](const DeviceEntry& dev) {
            total++;
            if (dev.isOnline()) {
                online++;
            }
            /* Show a temperature only if this room actually has a sensor. */
            if (dev.type == DeviceType::SENSOR && dev.isOnline()) {
                temp = cached_temp;
            }
            return true;
        });

        updateOLED_Room(channels[shown], room.name, total, online, temp);
        shown++;
        return true;
    });

    /* Blank any screen with no room behind it. */
    for (uint8_t i = shown; i < SCREENS; i++) {
        oledSelect(channels[i]);
        oled.clear();
        oled.drawString(0, 24, "No room", true);
        oled.update();
    }
}

/**
 * @brief Render light status on the LIGHTS OLED.
 */
static void updateOLED_Lights() {
    oledSelect(CH_LIGHTS);
    oled.clear();
    oled.drawString(0, 0, "LIGHTS", true);

    char buf[28];
    snprintf(buf, sizeof(buf), cached_light_on ? "ON" : "OFF");
    oled.drawString(0, 14, buf, true);

    snprintf(buf, sizeof(buf), "Level: %u%%", cached_light_level);
    oled.drawString(0, 28, buf, true);

    oled.drawRect(0, 44, 128, 10, true);
    oled.fillRect(2, 46, cached_light_level * 124 / BRIGHTNESS_MAX, 6, true);
    oled.update();
}

/**
 * @brief Render temperature/humidity on the CLIMATE OLED.
 */
static void updateOLED_Climate() {
    oledSelect(CH_CLIMATE);
    oled.clear();
    oled.drawString(0, 0, "CLIMATE", true);

    char buf[24];
    snprintf(buf, sizeof(buf), "%.1f C", cached_temp);
    oled.drawString(0, 18, buf, true);

    snprintf(buf, sizeof(buf), "%.0f%% hum", cached_humidity);
    oled.drawString(0, 34, buf, true);

    oled.drawRect(0, 50, 128, 10, true);
    int w = (int)(cached_temp * 124.0f / 50.0f);
    if (w < 0)
        w = 0;
    if (w > 124)
        w = 124;
    oled.fillRect(2, 52, w, 6, true);
    oled.update();
}

/* ═══════════════════════════════════════════════════════════════════════
 * E-PAPER — house status card (refreshes every 5 min)
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Redraw the e-paper house status card, then put the panel to sleep.
 */
static void updateEPaper() {
    ESP_LOGI(TAG, "E-paper refresh...");

    epaper.clear(EPAPER_WHITE);
    epaper.setRotation(1);

    epaper.drawString(5, 5, "SMART HOME", EPAPER_BLACK, 2);
    epaper.drawHLine(5, 22, 240, EPAPER_BLACK);

    DeviceDirectory& dir = DeviceDirectory::instance();

    char buf[48];
    snprintf(buf, sizeof(buf), "Devices: %u/%u online", dir.onlineCount(), dir.count());
    epaper.drawString(5, 30, buf, EPAPER_BLACK, 1);

    snprintf(buf, sizeof(buf), "Rooms: %u", RoomDirectory::instance().count());
    epaper.drawString(5, 45, buf, EPAPER_BLACK, 1);

    snprintf(buf, sizeof(buf), "%.1fC  %.0f%%", cached_temp, cached_humidity);
    epaper.drawString(5, 60, buf, EPAPER_BLACK, 1);

    snprintf(buf, sizeof(buf), "Rules: %u", AutomationEngine::instance().ruleCount());
    epaper.drawString(5, 75, buf, EPAPER_BLACK, 1);

    if (cached_temp > HOT_TEMP_C) {
        epaper.drawString(5, 95, "HIGH TEMP!", EPAPER_RED, 2);
    }

    epaper.drawHLine(5, 90, 240, EPAPER_BLACK);
    epaper.update();
    epaper.sleep();

    last_epaper_us = esp_timer_get_time();
    ESP_LOGI(TAG, "E-paper done");
}

/* ═══════════════════════════════════════════════════════════════════════
 * LVGL UI BUILD
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Build the LVGL tab UI (Home / Lights / Scenes / Setup).
 */
static void buildUI() {
    lv_obj_t* scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0f0f1a), 0);

    /* Tab bar with 4 tabs */
    tab_view = lv_tabview_create(scr);
    lv_tabview_set_tab_bar_size(tab_view, 30);

    lv_obj_t* t_home     = lv_tabview_add_tab(tab_view, "Home");
    lv_obj_t* t_lights   = lv_tabview_add_tab(tab_view, "Lights");
    lv_obj_t* t_scenes   = lv_tabview_add_tab(tab_view, "Scenes");
    lv_obj_t* t_settings = lv_tabview_add_tab(tab_view, "Setup");

    /* ── HOME ──────────────────────────────────────────────── */
    lv_obj_t* h_title = lv_label_create(t_home);
    lv_label_set_text(h_title, "Smart Home Dashboard");
    lv_obj_set_style_text_font(h_title, &lv_font_montserrat_16, 0);

    lbl_home_info = lv_label_create(t_home);
    lv_label_set_text(lbl_home_info, "Devices: -  Rooms: -");
    lv_obj_align(lbl_home_info, LV_ALIGN_TOP_LEFT, 0, 24);

    lbl_home_temp = lv_label_create(t_home);
    lv_label_set_text(lbl_home_temp, "--.- C  --% hum");
    lv_obj_set_style_text_font(lbl_home_temp, &lv_font_montserrat_28, 0);
    lv_obj_align(lbl_home_temp, LV_ALIGN_TOP_LEFT, 0, 50);

    /* Garage row */
    lv_obj_t* gar_row = lv_obj_create(t_home);
    lv_obj_set_size(gar_row, 300, 44);
    lv_obj_align(gar_row, LV_ALIGN_TOP_LEFT, 0, 100);
    lv_obj_set_flex_flow(gar_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(gar_row, 8, 0);
    lv_obj_set_style_bg_opa(gar_row, 0, 0);
    lv_obj_set_style_border_width(gar_row, 0, 0);

    const char* gar_lbl[] = {"Open", "Stop", "Close"};
    for (int i = 0; i < 3; i++) {
        lv_obj_t* b = lv_btn_create(gar_row);
        lv_obj_set_size(b, 85, 34);
        lv_obj_t* l = lv_label_create(b);
        lv_label_set_text(l, gar_lbl[i]);
        lv_obj_center(l);
    }

    /* ── LIGHTS ────────────────────────────────────────────── */
    lv_obj_t* lt = lv_label_create(t_lights);
    lv_label_set_text(lt, "Light Control");

    sw_light = lv_switch_create(t_lights);
    lv_obj_align(sw_light, LV_ALIGN_TOP_LEFT, 0, 24);

    lbl_bright_val = lv_label_create(t_lights);
    lv_label_set_text(lbl_bright_val, "Brightness: 0%");
    lv_obj_align(lbl_bright_val, LV_ALIGN_TOP_LEFT, 80, 28);

    slider_bright = lv_slider_create(t_lights);
    lv_obj_set_width(slider_bright, 280);
    lv_slider_set_range(slider_bright, 0, BRIGHTNESS_MAX);
    lv_obj_align(slider_bright, LV_ALIGN_TOP_LEFT, 0, 56);

    device_list = lv_list_create(t_lights);
    lv_obj_set_size(device_list, 300, 80);
    lv_obj_align(device_list, LV_ALIGN_TOP_LEFT, 0, 84);

    /* ── SCENES ────────────────────────────────────────────── */
    lv_obj_t* st = lv_label_create(t_scenes);
    lv_label_set_text(st, "Automation Rules");

    scene_list = lv_list_create(t_scenes);
    lv_obj_set_size(scene_list, 300, 140);
    lv_obj_align(scene_list, LV_ALIGN_TOP_LEFT, 0, 20);

    /* ── SETTINGS ──────────────────────────────────────────── */
    lv_obj_t* set_t = lv_label_create(t_settings);
    lv_label_set_text(set_t, "System Settings");

    lbl_ip_addr = lv_label_create(t_settings);
    lv_label_set_text(lbl_ip_addr, "IP: --");
    lv_obj_align(lbl_ip_addr, LV_ALIGN_TOP_LEFT, 0, 22);

    lbl_uptime = lv_label_create(t_settings);
    lv_label_set_text(lbl_uptime, "Uptime: 0m");
    lv_obj_align(lbl_uptime, LV_ALIGN_TOP_LEFT, 0, 40);

    lv_obj_t* btn_reboot = lv_btn_create(t_settings);
    lv_obj_set_size(btn_reboot, 120, 34);
    lv_obj_align(btn_reboot, LV_ALIGN_TOP_LEFT, 0, 64);
    lv_obj_t* br_lbl = lv_label_create(btn_reboot);
    lv_label_set_text(br_lbl, "Reboot");
    lv_obj_center(br_lbl);

    lv_obj_t* btn_factory = lv_btn_create(t_settings);
    lv_obj_set_size(btn_factory, 120, 34);
    lv_obj_align(btn_factory, LV_ALIGN_TOP_LEFT, 140, 64);
    lv_obj_set_style_bg_color(btn_factory, lv_color_hex(0xFF4444), 0);
    lv_obj_t* fr_lbl = lv_label_create(btn_factory);
    lv_label_set_text(fr_lbl, "Factory Reset");
    lv_obj_center(fr_lbl);

    /* Status bar */
    lbl_status = lv_label_create(scr);
    lv_label_set_text(lbl_status, "Ready");
    lv_obj_align(lbl_status, LV_ALIGN_BOTTOM_LEFT, 4, -2);
    lv_obj_set_style_text_color(lbl_status, lv_color_hex(0x888888), 0);
}

/* ═══════════════════════════════════════════════════════════════════════
 * LVGL UI UPDATE (called periodically)
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Refresh LVGL labels/widgets from cached ecosystem state.
 */
static void updateLVGL_Data() {
    DeviceDirectory& dir = DeviceDirectory::instance();

    char buf[64];

    /* Home tab */
    snprintf(buf, sizeof(buf), "Devices: %u/%u  Rooms: %u", dir.onlineCount(), dir.count(),
             RoomDirectory::instance().count());
    lv_label_set_text(lbl_home_info, buf);

    snprintf(buf, sizeof(buf), "%.1f C  %.0f%%", cached_temp, cached_humidity);
    lv_label_set_text(lbl_home_temp, buf);

    /* Lights tab */
    if (cached_light_on)
        lv_obj_add_state(sw_light, LV_STATE_CHECKED);
    else
        lv_obj_remove_state(sw_light, LV_STATE_CHECKED);

    lv_slider_set_value(slider_bright, cached_light_level, LV_ANIM_OFF);
    snprintf(buf, sizeof(buf), "Brightness: %u%%", cached_light_level);
    lv_label_set_text(lbl_bright_val, buf);

    /* Settings */
    int uptime_min = (int)(esp_timer_get_time() / 60000000LL);
    snprintf(buf, sizeof(buf), "Uptime: %dh %dm", uptime_min / 60, uptime_min % 60);
    lv_label_set_text(lbl_uptime, buf);

    /*
     * The two lists were created empty and never filled, so the Lights and
     * Scenes tabs were permanently blank. Rebuilt each refresh - the counts
     * are small (256 devices, 32 rules) and this runs twice a second.
     */
    lv_obj_clean(device_list);
    dir.forEach([&](const DeviceEntry& dev) {
        char item[64];
        snprintf(item, sizeof(item), "%s  %s  %s", dev.isOnline() ? LV_SYMBOL_OK : LV_SYMBOL_CLOSE,
                 dev.name[0] != '\0' ? dev.name : deviceTypeName(dev.type),
                 ModeEngine::instance().isOverridden(dev.uid) ? "(manual)" : "");
        lv_list_add_text(device_list, item);
        return true;
    });
    if (dir.count() == 0) {
        lv_list_add_text(device_list, "No devices paired - press PAIR");
    }

    lv_obj_clean(scene_list);
    RoomDirectory::instance().forEach([&](const RoomEntry& room) {
        char item[64];
        snprintf(item, sizeof(item), "%s: %s%s", room.name, currentModeName(room),
                 ModeEngine::instance().overrideCount(room.uid) > 0 ? " *" : "");
        lv_list_add_text(scene_list, item);
        return true;
    });
    if (RoomDirectory::instance().count() == 0) {
        lv_list_add_text(scene_list, "No rooms yet");
    }

    /* Status bar */
    snprintf(buf, sizeof(buf), "%u devices | %.1fC | %s", dir.onlineCount(), cached_temp,
             cached_garage_open ? "Garage OPEN" : "OK");
    lv_label_set_text(lbl_status, buf);
}

/* ═══════════════════════════════════════════════════════════════════════
 * INPUT HANDLING
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Debounce-poll all buttons and capacitive touch pads.
 */
static void pollInputs() {
    /* Update all polled inputs */
    btn_s1.update();
    btn_s2.update();
    btn_s3.update();
    btn_s4.update();
    btn_alloff.update();
    btn_mute.update();
    btn_pair.update();
    btn_power.update();
    tch_home.update();
    tch_lights.update();
    tch_scenes.update();
    tch_settings.update();
}

/**
 * @brief Handle scene / all-off / mute / pair / power button presses.
 */
static void handleButtons() {
    /*
     * Preset buttons apply a room mode house-wide. v1 called these "scenes"
     * and triggered rules by index, which silently did nothing when the rule
     * list was shorter than four. A mode is declarative: every room that has
     * it applies it, and rooms that do not are left alone.
     */
    struct {
        Button& btn;
        uint16_t mode;
        const char* label;
    } presets[] = {
            {btn_s1, MODE_ID_HOME, "Home"},
            {btn_s2, MODE_ID_SLEEP, "Sleep"},
            {btn_s3, MODE_ID_OUTSIDE, "Outside"},
    };
    for (auto& preset : presets) {
        if (!preset.btn.wasPressed()) {
            continue;
        }
        buzzer.click();
        applyModeEverywhere(preset.mode, preset.label);
    }

    /* S4 undoes manual fiddling: put every room back on its active mode. */
    if (btn_s4.wasPressed()) {
        buzzer.click();
        uint16_t restored = 0;
        RoomDirectory::instance().forEach([&](const RoomEntry& room) {
            uint8_t commanded = 0;
            if (ModeEngine::instance().snapBack(room.uid, &commanded) == ESP_OK) {
                restored = static_cast<uint16_t>(restored + commanded);
            }
            return true;
        });
        ESP_LOGI(TAG, "snap back: %u device(s) returned to their mode", restored);
        EventLogger::instance().info(EventCat::COMMAND, nullptr, "Snap back");
    }

    /* All OFF */
    if (btn_alloff.wasPressed()) {
        ESP_LOGW(TAG, "ALL OFF!");
        buzzer.alarm();
        allOff();
    }

    /* Mute */
    if (btn_mute.wasPressed()) {
        audio_muted = !audio_muted;
        buzzer.beep();
        ESP_LOGI(TAG, "Audio %s", audio_muted ? "MUTED" : "unmuted");
    }

    /* Pair */
    if (btn_pair.wasPressed()) {
        ESP_LOGI(TAG, "Entering pairing mode...");
        buzzer.success();
        openPairingWindow();
    }

    /* Power/sleep */
    if (btn_power.wasPressed()) {
        ESP_LOGI(TAG, "Power button");
        buzzer.click();
        /* Toggle backlight */
        static bool bl_on = true;
        bl_on             = !bl_on;
        lcd.setBacklight(bl_on);
    }
}

/**
 * @brief Capacitive touch pads switch LVGL tabs.
 */
static void handleTouch() {
    /* Capacitive touch pads switch LVGL tabs */
    if (tch_home.wasTouched()) {
        buzzer.click();
        lv_tabview_set_active(tab_view, 0, LV_ANIM_ON);
    }
    if (tch_lights.wasTouched()) {
        buzzer.click();
        lv_tabview_set_active(tab_view, 1, LV_ANIM_ON);
    }
    if (tch_scenes.wasTouched()) {
        buzzer.click();
        lv_tabview_set_active(tab_view, 2, LV_ANIM_ON);
    }
    if (tch_settings.wasTouched()) {
        buzzer.click();
        lv_tabview_set_active(tab_view, 3, LV_ANIM_ON);
    }
}

static int32_t last_enc_nav = 0;
static int32_t last_enc_adj = 0;

/**
 * @brief Encoder 1 switches tabs; encoder 2 adjusts brightness on Lights tab.
 */
static void handleEncoders() {
    /* Encoder 1: navigate — scrolls active LVGL list or switches tabs */
    int32_t nav       = enc_nav.getPosition();
    int32_t nav_delta = nav - last_enc_nav;
    if (nav_delta != 0) {
        last_enc_nav = nav;
        if (nav_delta > 0) {
            /* Next tab */
            uint32_t cur = lv_tabview_get_tab_active(tab_view);
            if (cur < 3)
                lv_tabview_set_active(tab_view, cur + 1, LV_ANIM_ON);
        } else {
            /* Prev tab */
            uint32_t cur = lv_tabview_get_tab_active(tab_view);
            if (cur > 0)
                lv_tabview_set_active(tab_view, cur - 1, LV_ANIM_ON);
        }
    }

    /* Encoder 1 push: select/confirm */
    if (enc_nav.wasButtonPressed()) {
        buzzer.click();
        ESP_LOGI(TAG, "Nav select");
    }

    /* Encoder 2: adjust — controls brightness when on Lights tab */
    int32_t adj       = enc_adj.getPosition();
    int32_t adj_delta = adj - last_enc_adj;
    if (adj_delta != 0) {
        last_enc_adj = adj;
        uint32_t tab = lv_tabview_get_tab_active(tab_view);
        if (tab == 1) { /* Lights tab */
            /*
             * Velocity-scaled rather than a flat step per detent. A slow turn
             * moves 2% so fine adjustment is intact; a flick crosses the whole
             * range in a few clicks. Same idea as a macOS volume slider.
             */
            int new_level = cached_light_level + enc_adj.scaledDelta(adj_delta, BRIGHTNESS_STEP);
            if (new_level < 0) {
                new_level = 0;
            }
            if (new_level > BRIGHTNESS_MAX) {
                new_level = BRIGHTNESS_MAX;
            }
            cached_light_level = static_cast<uint8_t>(new_level);

            const uint16_t uid = findOnlineOfType(DeviceType::LIGHT);
            commandDevice(uid, DeviceType::LIGHT, static_cast<uint8_t>(FnLight::SET_BRIGHTNESS),
                          &cached_light_level, 1);
        }
    }

    /* Encoder 2 push: confirm / toggle light */
    if (enc_adj.wasButtonPressed()) {
        buzzer.click();
        const uint16_t uid = findOnlineOfType(DeviceType::LIGHT);
        /* Only assume the light flipped if the command actually went out;
         * otherwise the UI shows a state no device is in. */
        if (commandDevice(uid, DeviceType::LIGHT, static_cast<uint8_t>(FnLight::TOGGLE))) {
            cached_light_on = !cached_light_on;
        }
    }
}

/* ═══════════════════════════════════════════════════════════════════════
 * CLOUD RELAY
 * ═══════════════════════════════════════════════════════════════════════
 *
 * The phone app queues commands with the cloud when it is away from home.
 * Nothing collected them: devices are on ESP-NOW with no IP stack, and the
 * cloud's per-device endpoint assumed each would poll for itself. This
 * controller is the only node with WiFi, so it drains the whole house's queue
 * and relays each command over the protocol.
 *
 * The address to send to arrives in the message. That works because claiming
 * goes through this controller — it pairs the device, learns its protocol UID,
 * and claims with both identifiers — so the cloud can put the wireless address
 * in the relay batch and no mapping table is needed here.
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Turn one relayed command into a protocol send.
 *
 * Returns false for anything it cannot map. That is reported back to the
 * cloud rather than dropped, because an unmappable command means the app and
 * the firmware disagree about the vocabulary, and that should be visible
 * somewhere rather than silently doing nothing.
 */
static bool relayCommand(const RelayCommand& command) {
    const uint16_t uid = command.protocol_uid;

    const DeviceEntry* dev = DeviceDirectory::instance().find(uid);
    if (dev == nullptr) {
        /* Claimed in the cloud but not paired here, or unpaired since. */
        ESP_LOGW(TAG, "relay: 0x%04X (%s) is not in this directory", uid, command.uid);
        return false;
    }

    uint8_t fn = 0;
    /* Three bytes because SET_RGB is the widest thing relayed. */
    uint8_t params[3] = {0};
    uint8_t param_len = 0;

    /* 0-100 quantities arrive as -1 when the field was absent, so "absent" and
     * "zero" stay distinguishable all the way from the cloud. */
    auto clamp100 = [](int32_t v) { return static_cast<uint8_t>(v > 100 ? 100 : v); };
    auto clamp255 = [](int32_t v) { return static_cast<uint8_t>(v > 255 ? 255 : v); };

    /* Same vocabulary the MQTT bridge speaks, for the same reason: these are
     * the v2 function codes, scoped by device type. */
    if (strcmp(command.cmd, "ON") == 0) {
        switch (dev->type) {
            case DeviceType::LIGHT:
                fn = static_cast<uint8_t>(FnLight::ON);
                break;
            case DeviceType::OUTLET:
                fn = static_cast<uint8_t>(FnOutlet::ON);
                break;
            case DeviceType::SWITCH:
                fn = static_cast<uint8_t>(FnSwitch::ON);
                break;
            case DeviceType::FAN:
                fn = static_cast<uint8_t>(FnFan::ON);
                break;
            default:
                break;
        }
    } else if (strcmp(command.cmd, "OFF") == 0) {
        switch (dev->type) {
            case DeviceType::LIGHT:
                fn = static_cast<uint8_t>(FnLight::OFF);
                break;
            case DeviceType::OUTLET:
                fn = static_cast<uint8_t>(FnOutlet::OFF);
                break;
            case DeviceType::SWITCH:
                fn = static_cast<uint8_t>(FnSwitch::OFF);
                break;
            case DeviceType::FAN:
                fn = static_cast<uint8_t>(FnFan::OFF);
                break;
            default:
                break;
        }
    } else if (strcmp(command.cmd, "TOGGLE") == 0) {
        switch (dev->type) {
            case DeviceType::LIGHT:
                fn = static_cast<uint8_t>(FnLight::TOGGLE);
                break;
            case DeviceType::OUTLET:
                fn = static_cast<uint8_t>(FnOutlet::TOGGLE);
                break;
            case DeviceType::SWITCH:
                fn = static_cast<uint8_t>(FnSwitch::TOGGLE);
                break;
            default:
                break;
        }
    } else if (strcmp(command.cmd, "SET_BRIGHTNESS") == 0 && dev->type == DeviceType::LIGHT) {
        if (command.brightness < 0) {
            return false;
        }
        fn        = static_cast<uint8_t>(FnLight::SET_BRIGHTNESS);
        params[0] = clamp100(command.brightness);
        param_len = 1;
    } else if (strcmp(command.cmd, "SET_RGB") == 0 && dev->type == DeviceType::LIGHT) {
        /* All three or none: a colour with a missing channel is not a colour,
         * and defaulting the absent one to zero would silently change the hue
         * the user picked. */
        if (command.r < 0 || command.g < 0 || command.b < 0) {
            return false;
        }
        fn        = static_cast<uint8_t>(FnLight::SET_RGB);
        params[0] = clamp255(command.r);
        params[1] = clamp255(command.g);
        params[2] = clamp255(command.b);
        param_len = 3;
    } else if (strcmp(command.cmd, "SET_SPEED") == 0 && dev->type == DeviceType::FAN) {
        if (command.speed < 0) {
            return false;
        }
        fn        = static_cast<uint8_t>(FnFan::SET_SPEED);
        params[0] = clamp255(command.speed);
        param_len = 1;
    } else if (dev->type == DeviceType::BLINDS) {
        /* Blinds share OPEN/CLOSE/STOP with a garage door but are a different
         * type with its own function codes, so they need their own branch
         * rather than falling into the one below. */
        if (strcmp(command.cmd, "OPEN") == 0) {
            fn = static_cast<uint8_t>(FnBlinds::OPEN);
        } else if (strcmp(command.cmd, "CLOSE") == 0) {
            fn = static_cast<uint8_t>(FnBlinds::CLOSE);
        } else if (strcmp(command.cmd, "STOP") == 0) {
            fn = static_cast<uint8_t>(FnBlinds::STOP);
        } else if (strcmp(command.cmd, "SET_POSITION") == 0) {
            if (command.position < 0) {
                return false;
            }
            fn        = static_cast<uint8_t>(FnBlinds::SET_POSITION);
            params[0] = clamp100(command.position);
            param_len = 1;
        }
    } else if (dev->type == DeviceType::GARAGE_DOOR) {
        if (strcmp(command.cmd, "OPEN") == 0)
            fn = static_cast<uint8_t>(FnGarage::OPEN);
        else if (strcmp(command.cmd, "CLOSE") == 0)
            fn = static_cast<uint8_t>(FnGarage::CLOSE);
        else if (strcmp(command.cmd, "STOP") == 0)
            fn = static_cast<uint8_t>(FnGarage::STOP);
    } else if (dev->type == DeviceType::LOCK) {
        /* Explicit only: no "anything that is not LOCK unlocks the door". */
        if (strcmp(command.cmd, "LOCK") == 0)
            fn = static_cast<uint8_t>(FnLock::LOCK);
        else if (strcmp(command.cmd, "UNLOCK") == 0)
            fn = static_cast<uint8_t>(FnLock::UNLOCK);
    }

    if (fn == 0) {
        ESP_LOGW(TAG, "relay: %s is not valid for a %s", command.cmd, deviceTypeName(dev->type));
        return false;
    }

    return commandDevice(uid, dev->type, fn, param_len ? params : nullptr, param_len);
}

/* ═══════════════════════════════════════════════════════════════════════
 * PROTOCOL HANDLERS
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Commands addressed to the controller itself.
 *
 * DeviceRuntime already answers everything universal - ping, identify, query
 * state, reboot. What is left is the controller's own vocabulary, which is
 * how a wall panel or the phone app asks the house to change mode.
 */
static AckStatus onControllerCommand(uint16_t src_uid, uint8_t fn, const uint8_t* params,
                                     uint8_t len) {
    switch (static_cast<FnController>(fn)) {
        case FnController::APPLY_MODE: {
            /*
             * params[0..1] = mode id. A room controller applies this to its
             * own room; the main controller has no single room, so it applies
             * the mode to every room that defines it.
             */
            if (len < 2) {
                return AckStatus::BAD_PARAMS;
            }
            applyModeEverywhere(protoGetU16(params), "remote mode");
            return AckStatus::OK;
        }

        case FnController::RECORD_MODE: {
            /* Recording is per room - the house has no combined state to
             * capture. params[0..1] = mode id, [2..3] = room uid. */
            if (len < 4) {
                return AckStatus::BAD_PARAMS;
            }
            const uint16_t mode_id  = protoGetU16(params + 0);
            const uint16_t room_uid = protoGetU16(params + 2);
            if (!RoomDirectory::instance().contains(room_uid)) {
                return AckStatus::BAD_PARAMS;
            }
            return ModeEngine::instance().recordMode(room_uid, mode_id, "Recorded") == ESP_OK
                           ? AckStatus::OK
                           : AckStatus::FAIL;
        }

        case FnController::CLEAR_OVERRIDES:
            RoomDirectory::instance().forEach([](const RoomEntry& room) {
                ModeEngine::instance().clearOverrides(room.uid);
                return true;
            });
            return AckStatus::OK;

        case FnController::REQUEST_LIST:
            /* The main controller is the origin of the device list, not a
             * relay of one. The phone app reads it over the REST API. */
            return AckStatus::NOT_SUPPORTED;

        case FnController::FORWARD:
            /* Relaying is a room controller's job. */
            return AckStatus::NOT_SUPPORTED;
    }

    ESP_LOGD(TAG, "unhandled controller fn 0x%02X from 0x%04X", fn, src_uid);
    return AckStatus::UNKNOWN_FN;
}

/** @brief The controller's own status, for anything that queries it. */
static uint8_t controllerStatus(uint8_t* out, uint8_t max) {
    if (max < 4) {
        return 0;
    }
    out[0] = static_cast<uint8_t>(DeviceDirectory::instance().count());
    out[1] = static_cast<uint8_t>(DeviceDirectory::instance().onlineCount());
    out[2] = static_cast<uint8_t>(RoomDirectory::instance().count());
    out[3] = audio_muted ? 1 : 0;
    return 4;
}

/**
 * @brief Cache state reported by any device and forward it to MQTT/HA.
 */
static void onPeerState(uint16_t src_uid, DeviceType type, uint8_t function_code,
                        const uint8_t* params, uint8_t len) {
    (void)function_code;

    /* Feed the mode engine first, so recording a mode captures real state. */
    ModeEngine::instance().observeState(src_uid, type, params, len);

    switch (type) {
        case DeviceType::SENSOR:
            /* [temp f32][humidity f32][motion][light] */
            if (len >= 8) {
                cached_temp     = protoGetF32(params + 0);
                cached_humidity = protoGetF32(params + 4);
            }
            break;

        case DeviceType::LIGHT:
            /* [on][brightness][r][g][b][colour_temp] */
            if (len >= 2) {
                cached_light_on    = params[0] != 0;
                cached_light_level = params[1];
            }
            break;

        case DeviceType::GARAGE_DOOR:
            /* [position 0-100][is_moving]; anything off the floor is "open". */
            if (len >= 1) {
                cached_garage_open = params[0] > 0;
            }
            break;

        default:
            break;
    }

    /*
     * Mirror to MQTT for every type, not just the three the panel caches.
     * Doing it here rather than in each branch means a new device type is
     * bridged as soon as the protocol knows about it.
     */
    const DeviceEntry* dev = DeviceDirectory::instance().find(src_uid);
    if (dev != nullptr) {
        mqttPublishDeviceState(*dev, params, len);
    }
}

/** @brief Announce new pairing candidates so the user knows to press PAIR. */
static void onPairCandidate(const PairCandidate& candidate) {
    ESP_LOGI(TAG, "%s waiting to pair - press PAIR to accept", deviceTypeName(candidate.type));
    if (!audio_muted) {
        buzzer.chirp();
    }
}

/** @brief Log devices joining or leaving. */
static void onDirectoryEvent(DirectoryEvent event, const DeviceEntry& entry) {
    switch (event) {
        case DirectoryEvent::ADDED:
            ESP_LOGI(TAG, "\"%s\" paired (uid 0x%04X)", entry.name, entry.uid);
            EventLogger::instance().info(EventCat::PAIRING, nullptr, entry.name);
            /* Appear in Home Assistant straight away rather than at the next
             * reconnect. */
            mqttPublishDiscoveryFor(entry);
            break;
        case DirectoryEvent::REMOVED:
            ESP_LOGI(TAG, "\"%s\" unpaired", entry.name);
            mqttRetractDiscovery(entry);
            break;
        case DirectoryEvent::ONLINE:
            ESP_LOGI(TAG, "\"%s\" online", entry.name);
            mqttPublishAvailability(entry);
            break;
        case DirectoryEvent::OFFLINE:
            ESP_LOGW(TAG, "\"%s\" offline", entry.name);
            EventLogger::instance().warn(EventCat::SYSTEM, nullptr, entry.name);
            mqttPublishAvailability(entry);
            break;
        case DirectoryEvent::UPDATED:
            /* A rename changes the HA entity name. */
            mqttPublishDiscoveryFor(entry);
            break;
    }
}

/* ═══════════════════════════════════════════════════════════════════════
 * HARDWARE INIT
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Initialize all displays, inputs, and the buzzer.
 */
static void initHardware() {
    ESP_LOGI(TAG, "Initializing hardware...");

    /* ILI9341 display */
    if (lcd.init()) {
        lcd.setRotation(1); /* Landscape */
        lcd.fillScreen(COLOR_BLACK);
        lcd.setBacklight(true);
        ESP_LOGI(TAG, "  ILI9341 OK");
    } else {
        ESP_LOGE(TAG, "  ILI9341 FAILED");
    }

    /* XPT2046 touch (shares SPI bus, call after lcd.init) */
    if (xpt.init()) {
        xpt.setCalibration(200, 3800, 300, 3700);
        xpt.setScreenSize(320, 240);
        xpt.setRotation(1);
        ESP_LOGI(TAG, "  XPT2046 OK");
    } else {
        ESP_LOGE(TAG, "  XPT2046 FAILED");
    }

    /* PCA9548A I2C mux */
    if (mux.init()) {
        ESP_LOGI(TAG, "  PCA9548A OK");
    } else {
        ESP_LOGE(TAG, "  PCA9548A FAILED");
    }

    /* SSD1306 OLEDs (init on first use via oledSelect) */
    ESP_LOGI(TAG, "  SSD1306 x5 ready (init on demand)");

    /* EPaper */
    if (epaper.init()) {
        ESP_LOGI(TAG, "  EPaper OK");
    } else {
        ESP_LOGE(TAG, "  EPaper FAILED");
    }

    /* Encoders */
    enc_nav.init();
    enc_adj.init();
    ESP_LOGI(TAG, "  Encoders OK");

    /* Buttons */
    btn_s1.init();
    btn_s2.init();
    btn_s3.init();
    btn_s4.init();
    btn_alloff.init();
    btn_mute.init();
    btn_pair.init();
    btn_power.init();
    ESP_LOGI(TAG, "  Buttons x8 OK");

    /* Touch sensors */
    tch_home.init();
    tch_lights.init();
    tch_scenes.init();
    tch_settings.init();
    ESP_LOGI(TAG, "  Touch x4 OK");

    /* Buzzer */
    buzzer.init();
    ESP_LOGI(TAG, "  Buzzer OK");
}

/* ═══════════════════════════════════════════════════════════════════════
 * LVGL INIT
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief Initialize LVGL: draw buffers, display driver, touch driver, mutex.
 */
static void initLVGL() {
    lv_init();

    /* Allocate draw buffers (PSRAM preferred) */
    draw_buf1 = (uint8_t*)heap_caps_malloc(DRAW_BUF_SIZE, MALLOC_CAP_DMA);
    draw_buf2 = (uint8_t*)heap_caps_malloc(DRAW_BUF_SIZE, MALLOC_CAP_DMA);

    /* If PSRAM/DMA-capable memory isn't available, these come back NULL.
     * Handing NULL to lv_display_set_buffers() below would crash later,
     * inside LVGL's own flush machinery, far from this actual root cause -
     * fail loudly here instead and restart rather than limp along. */
    if (draw_buf1 == nullptr || draw_buf2 == nullptr) {
        ESP_LOGE(
                TAG,
                "Failed to allocate LVGL draw buffers (%d bytes each, DMA-capable) - out of memory",
                (int)DRAW_BUF_SIZE);
        esp_restart();
    }

    /* Display driver */
    lv_disp = lv_display_create(320, 240);
    lv_display_set_flush_cb(lv_disp, lvgl_flush_cb);
    lv_display_set_buffers(lv_disp, draw_buf1, draw_buf2, DRAW_BUF_SIZE,
                           LV_DISPLAY_RENDER_MODE_PARTIAL);

    /* Touch driver */
    lv_touch_dev = lv_indev_create();
    lv_indev_set_type(lv_touch_dev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(lv_touch_dev, lvgl_touch_cb);

    lvgl_mutex = xSemaphoreCreateMutex();

    ESP_LOGI(TAG, "LVGL initialized");
}

/* ═══════════════════════════════════════════════════════════════════════
 * LVGL TICK TASK
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * @brief FreeRTOS task feeding LVGL's tick counter.
 */
static void lvgl_tick_task(void* arg) {
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(LVGL_TICK_MS));
        lv_tick_inc(LVGL_TICK_MS);
    }
}

/**
 * @brief FreeRTOS task running LVGL's timer handler under the UI mutex.
 */
static void lvgl_handler_task(void* arg) {
    while (true) {
        if (xSemaphoreTake(lvgl_mutex, pdMS_TO_TICKS(LVGL_MUTEX_WAIT_MS))) {
            lv_timer_handler();
            xSemaphoreGive(lvgl_mutex);
        }
        vTaskDelay(pdMS_TO_TICKS(LVGL_HANDLER_MS));
    }
}

/* ═══════════════════════════════════════════════════════════════════════
 * MAIN
 * ═══════════════════════════════════════════════════════════════════════ */

extern "C" void app_main() {
    ESP_LOGI(TAG, "╔══════════════════════════════════════════════════╗");
    ESP_LOGI(TAG, "║    MAIN HOUSE CONTROLLER v2.1                    ║");
    ESP_LOGI(TAG, "║    + MQTT Bridge for Home Assistant               ║");
    ESP_LOGI(TAG, "╚══════════════════════════════════════════════════╝");

    /* NVS */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    /* Ecosystem init. DeviceRuntime brings up NVS, identity, the protocol,
     * ESP-NOW and the heartbeat; everything below is controller-only. */
    ConfigStore::instance().begin();
    EventLogger::instance().begin();

    /* Hardware init */
    initHardware();

    /* Startup chime */
    buzzer.success();

    /* LVGL */
    initLVGL();
    buildUI();

    /* Start LVGL tasks */
    xTaskCreatePinnedToCore(lvgl_tick_task, "lv_tick", 2048, nullptr, 5, nullptr, 1);
    xTaskCreatePinnedToCore(lvgl_handler_task, "lv_task", 8192, nullptr, 4, nullptr, 1);

    DeviceRuntimeConfig rt_cfg;
    rt_cfg.type        = DeviceType::MAIN_CONTROLLER;
    rt_cfg.fw_version  = FW_VERSION;
    rt_cfg.hw_revision = HW_REVISION;
    rt_cfg.on_command  = onControllerCommand;
    rt_cfg.status      = controllerStatus;
    rt_cfg.on_identify = []() { buzzer.chirp(); };

    if (DeviceRuntime::instance().begin(rt_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "runtime failed to start - the panel still works locally");
    }

    /*
     * Claim the reserved UID. The main controller is not paired by anyone - it
     * is the thing that pairs others - so it assigns its own. This has to
     * happen after the runtime (which owns DeviceIdentity::begin) but before
     * the first tick, otherwise PairingAgent sees an unpaired device and starts
     * announcing the controller as something looking for an owner.
     */
    {
        DeviceIdentity& me = DeviceIdentity::instance();
        if (me.uid() != UID_MAIN_CONTROLLER) {
            me.setUid(UID_MAIN_CONTROLLER);
        }
        if (me.name()[0] == '\0') {
            me.setName("House Controller");
        }
    }

    /* Directories and engines. The main controller is the authority for the
     * whole house, so all of them live here. */
    DeviceDirectory::instance().begin();
    DeviceDirectory::instance().setEventCallback(onDirectoryEvent);
    RoomDirectory::instance().begin();
    ModeEngine::instance().begin();
    AutomationEngine::instance().begin();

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

    /* Web server — SoftAP + REST dashboard (web_api.h exports free functions,
     * not a singleton). Open AP for now; set a password to switch to WPA2. */
    web_api_start("SmartyyHome-Hub", nullptr);

    /* MQTT bridge to Home Assistant */
    initMQTT();

    /*
     * Cloud relay: commands the app queued while away from home. All three
     * settings live in NVS; with no cloud URL configured the relay simply does
     * not start, and everything local keeps working.
     */
    {
        char cloud_url[128];
        char cloud_uid[40];
        char cloud_key[80];
        ConfigStore& cfg = ConfigStore::instance();
        cfg.getString("cloud_url", cloud_url, sizeof(cloud_url), "");
        cfg.getString("cloud_uid", cloud_uid, sizeof(cloud_uid), "");
        cfg.getString("cloud_key", cloud_key, sizeof(cloud_key), "");

        if (cloud_url[0] != '\0' && cloud_uid[0] != '\0' && cloud_key[0] != '\0') {
            if (CloudRelay::instance().begin(cloud_url, cloud_uid, cloud_key, relayCommand) !=
                ESP_OK) {
                ESP_LOGE(TAG, "cloud relay refused its configuration");
            }
        } else {
            ESP_LOGI(TAG, "no cloud configured - remote control is off, local is unaffected");
        }
    }

    /* Setup wizard (runs once) */
    SetupWizard& wiz = SetupWizard::instance();
    if (wiz.needsSetup()) {
        ESP_LOGI(TAG, "First boot — launching setup wizard");
        wiz.launch(nullptr); /* no completion callback needed */
    }

    /* Initial display updates */
    updateOLED_Rooms();
    updateOLED_Lights();
    updateOLED_Climate();
    updateEPaper();

    EventLogger::instance().info(EventCat::SYSTEM, nullptr, "Controller started");
    ESP_LOGI(TAG, "Controller ready.\n");

    /* ═══════════════════════════════════════════════════════════════
     * MAIN LOOP
     * ═══════════════════════════════════════════════════════════════ */

    uint32_t loop = 0;

    while (true) {
        /* Poll all physical inputs */
        pollInputs();
        handleButtons();
        handleTouch();
        handleEncoders();

        /* Update OLEDs at different rates */
        if (loop % OLED_FAST_EVERY == 0) { /* Every 1s */
            updateOLED_Lights();
            updateOLED_Climate();
        }
        if (loop % OLED_SLOW_EVERY == 0) { /* Every 3s */
            updateOLED_Rooms();
        }

        /* Update LVGL data */
        if (loop % LVGL_DATA_EVERY == 0) { /* Every 500ms */
            if (xSemaphoreTake(lvgl_mutex, pdMS_TO_TICKS(LVGL_UI_MUTEX_WAIT_MS))) {
                updateLVGL_Data();
                xSemaphoreGive(lvgl_mutex);
            }
        }

        /* E-paper refresh every 5 minutes */
        if (esp_timer_get_time() - last_epaper_us > EPAPER_INTERVAL_US) {
            updateEPaper();
        }

        /* Ecosystem ticks */
        DeviceRuntime::instance().tick();
        Notify::instance().update();
        CloudRelay::instance().update();

        /* Once a second is plenty for anything time- rather than event-driven,
         * and keeps the 100 ms input loop responsive. */
        if (loop % OLED_FAST_EVERY == 0) {
            DeviceDirectory::instance().sweepStale();
            PairingManager::instance().sweepExpired();
            AutomationEngine::instance().evaluateRules();
            AutomationEngine::instance().runDueTasks();
            AutomationEngine::instance().expireOverrides();
        }

        loop++;
        vTaskDelay(pdMS_TO_TICKS(MAIN_LOOP_PERIOD_MS));
    }
}
